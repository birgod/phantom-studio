#include "render/PhEnvironmentMap.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

// Fragment uniform block — must match env_irradiance.frag.hlsl and
// env_reflection.frag.hlsl EnvBlock.
struct EnvPrefilterBlock {
  float params[4];
  float source[4]; // x=1 when the source holds linear light (filled by runPass)
};
static_assert(sizeof(EnvPrefilterBlock) == 32,
              "EnvPrefilterBlock must be 32 bytes");

namespace {

// The irradiance map is a cosine convolution, so it holds nothing sharper than
// a gradient; this is as much resolution as it can carry.
constexpr int IrradianceWidth = 64;
constexpr int IrradianceHeight = 32;

// Mip 0 is the mirror reflection, so it wants real resolution; the rougher
// levels blur it away.
constexpr int ReflectionWidth = 256;
constexpr int ReflectionHeight = 128;
constexpr uint32_t ReflectionMipCount = 6;

// Hemisphere walk step for the irradiance convolution, in radians. About 2500
// samples per texel -- affordable because the map is small and only
// re-convolved when the source changes.
constexpr float IrradianceStep = 0.025f;

// Importance samples per texel of the reflection prefilter. Rougher levels
// spread their lobe wider and need more of them to stop sparkling.
uint32_t reflectionSampleCount(uint32_t mip) { return 32u + 32u * mip; }

} // namespace

struct PhEnvironmentMap::Impl {
  std::unique_ptr<PhGpuTexture> irradiance;
  std::unique_ptr<PhGpuTexture> reflection;
  std::unique_ptr<PhGpuSampler> sampler;

  std::unique_ptr<PhGpuShader> irradianceShader;
  std::shared_ptr<PhGpuPipeline> irradiancePipeline;
  std::unique_ptr<PhGpuShader> reflectionShader;
  std::shared_ptr<PhGpuPipeline> reflectionPipeline;

  bool dirty = true;
  // What the current maps were convolved from, so an unchanged source is not
  // convolved twice. The version is what catches a source rewritten in place.
  const PhTextureResource *convolvedSource = nullptr;
  uint64_t convolvedVersion = 0;
  PhEnvironmentLayout convolvedLayout = PhEnvironmentLayout::Equirectangular;

  bool ensureResources();
  bool runPass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
               PhGpuTexture &source, PhGpuSampler &sourceSampler,
               PhGpuTexture &target, uint32_t mipLevel,
               const EnvPrefilterBlock &block);
};

bool PhEnvironmentMap::Impl::ensureResources() {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  if (!sampler) {
    auto smp = device->newSampler();
    smp->setMinFilter(PhGpuSamplerFilter::Linear);
    smp->setMagFilter(PhGpuSamplerFilter::Linear);
    // Wrapping in u is what makes the equirectangular seam disappear; v is
    // clamped because there is nothing past a pole.
    smp->setAddressModeU(PhGpuSamplerAddressMode::Repeat);
    smp->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    // Mip filtering is linear for every sampler the device makes, which is what
    // lets a material read its roughness as a fractional mip level.
    if (!smp->create()) {
      PH_LOG_ERROR("PhEnvironmentMap: sampler create failed");
      return false;
    }
    sampler = std::move(smp);
  }

  auto makeTarget = [&](int width, int height, uint32_t mips) {
    auto texture = device->newTexture();
    if (!texture)
      return std::unique_ptr<PhGpuTexture>();
    texture->setType(PhGpuTextureType::Texture2D);
    // Linear HDR: the whole point is to keep an environment brighter than one.
    texture->setFormat(PhGpuTextureFormat::RGBA16F);
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    texture->setSize(width, height);
    texture->setMipLevels(mips);
    if (!texture->create())
      return std::unique_ptr<PhGpuTexture>();
    return texture;
  };

  if (!irradiance) {
    irradiance = makeTarget(IrradianceWidth, IrradianceHeight, 1);
    if (!irradiance)
      return false;
  }
  if (!reflection) {
    reflection =
        makeTarget(ReflectionWidth, ReflectionHeight, ReflectionMipCount);
    if (!reflection)
      return false;
  }

  auto build = [&](const char *fragPath,
                   std::unique_ptr<PhGpuShader> &outShader,
                   std::shared_ptr<PhGpuPipeline> &outPipeline) {
    if (outPipeline && outPipeline->isValid())
      return true;

    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(fragPath)) {
      PH_LOG_ERROR("PhEnvironmentMap: failed to load {}", fragPath);
      return false;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(1);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = {PhGpuTextureFormat::RGBA16F};
    desc.sampleCount = PhGpuSampleCount::Count1;

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhEnvironmentMap: pipeline create failed for {}", fragPath);
      return false;
    }
    outShader = std::move(shader);
    outPipeline = std::move(pipeline);
    return true;
  };

  return build("exe://shader/env_irradiance.frag.spv", irradianceShader,
               irradiancePipeline) &&
         build("exe://shader/env_reflection.frag.spv", reflectionShader,
               reflectionPipeline);
}

bool PhEnvironmentMap::Impl::runPass(PhGpuCommandBuffer &cb,
                                     PhGpuPipeline &pipeline,
                                     PhGpuTexture &source,
                                     PhGpuSampler &sourceSampler,
                                     PhGpuTexture &target, uint32_t mipLevel,
                                     const EnvPrefilterBlock &passBlock) {
  EnvPrefilterBlock block = passBlock;
  block.source[0] = phHoldsLinearLight(source.format()) ? 1.0f : 0.0f;
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.mipLevel = mipLevel;
  // Clear rather than load: the pass overwrites every texel anyway, and a
  // level that is never reached this way holds defined black instead of
  // whatever the GPU last had in that memory.
  color.clear = true;
  color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  color.store = true;

  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;

  cb.bindGraphicsPipeline(pipeline);
  cb.bindFragmentSampler(0, source, sourceSampler);
  cb.pushFragmentUniformData(
      0, PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
  cb.draw(3);
  cb.endRenderPass();
  return true;
}

PhEnvironmentMap::PhEnvironmentMap() : _impl(std::make_unique<Impl>()) {}
PhEnvironmentMap::~PhEnvironmentMap() = default;

void PhEnvironmentMap::markDirty() { _impl->dirty = true; }

PhGpuTexture *PhEnvironmentMap::irradiance() const {
  return _impl->irradiance.get();
}
PhGpuTexture *PhEnvironmentMap::reflection() const {
  return _impl->reflection.get();
}
PhGpuSampler *PhEnvironmentMap::sampler() const { return _impl->sampler.get(); }
uint32_t PhEnvironmentMap::reflectionMipCount() const {
  return ReflectionMipCount;
}

bool PhEnvironmentMap::isReady() const {
  return _impl->irradiance && _impl->irradiance->isValid() &&
         _impl->reflection && _impl->reflection->isValid() && !_impl->dirty;
}

bool PhEnvironmentMap::update(PhTextureResource &source,
                              PhEnvironmentLayout layout) {
  if (!_impl->ensureResources())
    return false;

  PhGpuTexture *sourceTexture = source.getGpuTexture();
  PhGpuSampler *sourceSampler = source.getGpuSampler();
  if (!sourceTexture || !sourceSampler)
    return false;

  const bool sourceChanged = _impl->convolvedSource != &source ||
                             _impl->convolvedVersion != source.getVersion() ||
                             _impl->convolvedLayout != layout;
  if (!_impl->dirty && !sourceChanged)
    return true;

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto cb = gs->getDevice()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return false;

  const auto layoutValue = static_cast<float>(static_cast<int32_t>(layout));
  // The rotation is applied where the environment is read, not baked in, so the
  // maps survive a turn of the sky without re-convolving.
  constexpr float rotation = 0.0f;

  EnvPrefilterBlock irradianceBlock{};
  irradianceBlock.params[0] = layoutValue;
  irradianceBlock.params[1] = rotation;
  irradianceBlock.params[2] = IrradianceStep;
  if (!_impl->runPass(*cb, *_impl->irradiancePipeline, *sourceTexture,
                      *sourceSampler, *_impl->irradiance, 0, irradianceBlock))
    return false;

  for (uint32_t mip = 0; mip < ReflectionMipCount; ++mip) {
    EnvPrefilterBlock block{};
    block.params[0] = layoutValue;
    block.params[1] = rotation;
    block.params[2] = ReflectionMipCount > 1
                          ? static_cast<float>(mip) /
                                static_cast<float>(ReflectionMipCount - 1)
                          : 0.0f;
    block.params[3] = static_cast<float>(reflectionSampleCount(mip));
    if (!_impl->runPass(*cb, *_impl->reflectionPipeline, *sourceTexture,
                        *sourceSampler, *_impl->reflection, mip, block))
      return false;
  }

  // Only now is the work on its way to the GPU; nothing may read these maps
  // before this returns.
  cb->submit();

  _impl->dirty = false;
  _impl->convolvedSource = &source;
  _impl->convolvedVersion = source.getVersion();
  _impl->convolvedLayout = layout;
  return true;
}

void PhEnvironmentMap::invalidate() {
  _impl->irradiancePipeline.reset();
  _impl->irradianceShader.reset();
  _impl->reflectionPipeline.reset();
  _impl->reflectionShader.reset();
  _impl->sampler.reset();
  _impl->irradiance.reset();
  _impl->reflection.reset();
  _impl->convolvedSource = nullptr;
  _impl->convolvedVersion = 0;
  _impl->dirty = true;
}

bool phEnvUvToDirection(const PhVector2f &uv, PhEnvironmentLayout layout,
                        PhVector3f &direction) {
  constexpr float kPi = std::numbers::pi_v<float>;
  switch (layout) {
  case PhEnvironmentLayout::Equirectangular: {
    const float phi = (uv.x() - 0.5f) * 2.0f * kPi;
    const float theta = uv.y() * kPi;
    const float sinTheta = std::sin(theta);
    direction = PhVector3f(-sinTheta * std::sin(phi), std::cos(theta),
                           -sinTheta * std::cos(phi));
    return true;
  }
  case PhEnvironmentLayout::Domemaster: {
    const float px = (uv.x() - 0.5f) * 2.0f;
    const float py = (uv.y() - 0.5f) * 2.0f;
    const float r = std::hypot(px, py);
    if (r > 1.0f)
      return false;
    const float theta = r * 0.5f * kPi;
    const float phi = std::atan2(py, px);
    const float sinTheta = std::sin(theta);
    direction = PhVector3f(sinTheta * std::cos(phi), std::cos(theta),
                           sinTheta * std::sin(phi));
    return true;
  }
  case PhEnvironmentLayout::CubemapCross: {
    const float gridX = uv.x() * 4.0f;
    const float gridY = uv.y() * 3.0f;
    const float cellX = std::floor(gridX);
    const float cellY = std::floor(gridY);
    const float fx = (gridX - cellX) * 2.0f - 1.0f;
    const float fy = (gridY - cellY) * 2.0f - 1.0f;
    PhVector3f d;
    if (cellY == 1.0f) {
      if (cellX == 0.0f)
        d = PhVector3f(-1.0f, -fy, fx);
      else if (cellX == 1.0f)
        d = PhVector3f(fx, -fy, 1.0f);
      else if (cellX == 2.0f)
        d = PhVector3f(1.0f, -fy, -fx);
      else
        d = PhVector3f(-fx, -fy, -1.0f);
    } else if (cellX == 1.0f) {
      d = cellY == 0.0f ? PhVector3f(fx, 1.0f, fy) : PhVector3f(fx, -1.0f, -fy);
    } else {
      return false;
    }
    direction = PhVector3f(d.normalized());
    return true;
  }
  }
  return false;
}
