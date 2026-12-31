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
#include "math/PhHalf.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

// Fragment uniform block — must match the EnvBlock of env_gather.frag.hlsl,
// env_irradiance.frag.hlsl and env_reflection.frag.hlsl.
struct EnvPrefilterBlock {
  float params[4];
  // x=1 when the source holds linear light (filled by runPass), y=the mip level
  // the reflection starts at.
  float source[4];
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
constexpr uint32_t ReflectionMipCount = 6;

// The light gathered from the source, which the convolutions read instead of
// it: at least as fine as either map, with mips for the reflection's wide
// lobes.
constexpr int LightWidth = 1024;
constexpr uint32_t LightMipCount = 9;

// And gathered again for the irradiance, which sums all of it for every texel.
constexpr int CoarseWidth = 128;
constexpr int CoarseHeight = 64;

// Samples a texel each way, for every pixel of the source to be in one. Beyond
// this (a source of 16384 pixels) some are left out rather than have a frame
// wait.
constexpr int MaxGatherCount = 16;

int gatherCount(uint32_t sourceWidth, uint32_t sourceHeight, int width,
                int height) {
  const auto pixels = [](uint32_t source, int target) {
    return (static_cast<int>(source) + target - 1) / target;
  };
  return std::clamp(
      std::max(pixels(sourceWidth, width), pixels(sourceHeight, height)), 1,
      MaxGatherCount);
}

// Importance samples per texel of the reflection prefilter: few enough for a
// video to be the surroundings, enough for a sun in them to be smooth.
constexpr uint32_t ReflectionSampleCount = 256;
constexpr int ReflectionWidth = 256;

} // namespace

struct PhEnvironmentMap::Impl {
  std::unique_ptr<PhGpuTexture> light;
  std::unique_ptr<PhGpuTexture> coarseLight;
  std::unique_ptr<PhGpuTexture> irradiance;
  std::unique_ptr<PhGpuTexture> reflection;
  std::unique_ptr<PhGpuSampler> sampler;

  std::unique_ptr<PhGpuShader> gatherShader;
  std::shared_ptr<PhGpuPipeline> gatherPipeline;
  std::unique_ptr<PhGpuShader> irradianceShader;
  std::shared_ptr<PhGpuPipeline> irradiancePipeline;
  std::unique_ptr<PhGpuShader> reflectionShader;
  std::shared_ptr<PhGpuPipeline> reflectionPipeline;

  PhLightAround around;
  // Which convolution `around` is of, and which was the last.
  uint64_t aroundOf = 0;
  uint64_t convolutions = 0;
  std::vector<uint16_t> aroundPixels; // half floats, rgba

  bool dirty = true;
  int reflectionWidth = ReflectionWidth;
  uint32_t samples = ReflectionSampleCount;
  // What the current maps were convolved from, so an unchanged source is not
  // convolved twice. The version is what catches a source rewritten in place.
  const PhTextureResource *convolvedSource = nullptr;
  uint64_t convolvedVersion = 0;
  PhEnvironmentLayout convolvedLayout = PhEnvironmentLayout::Equirectangular;

  int lightWidth() const { return std::max(LightWidth, reflectionWidth); }
  bool ensureResources();
  bool convolve(PhGpuTexture &source, PhGpuSampler &sampler,
                PhEnvironmentLayout layout);
  bool runPass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
               PhGpuTexture &source, PhGpuSampler &sourceSampler,
               PhGpuTexture &target, uint32_t mipLevel,
               const EnvPrefilterBlock &block);
};

bool PhEnvironmentMap::Impl::ensureResources() {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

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

  if (!light) {
    light = makeTarget(lightWidth(), lightWidth() / 2, LightMipCount);
    if (!light)
      return false;
  }
  if (!coarseLight) {
    coarseLight = makeTarget(CoarseWidth, CoarseHeight, 1);
    if (!coarseLight)
      return false;
  }
  if (!irradiance) {
    irradiance = makeTarget(IrradianceWidth, IrradianceHeight, 1);
    if (!irradiance)
      return false;
  }
  if (!reflection) {
    reflection =
        makeTarget(reflectionWidth, reflectionWidth / 2, ReflectionMipCount);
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

  return build("exe://shader/env_gather.frag.spv", gatherShader,
               gatherPipeline) &&
         build("exe://shader/env_irradiance.frag.spv", irradianceShader,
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

  PhGpuTexture *sourceTexture = source.gpuTexture();
  PhGpuSampler *sourceSampler = source.gpuSampler();
  if (!sourceTexture || !sourceSampler)
    return false;

  const bool sourceChanged = _impl->convolvedSource != &source ||
                             _impl->convolvedVersion != source.version() ||
                             _impl->convolvedLayout != layout;
  if (!_impl->dirty && !sourceChanged)
    return true;
  if (!_impl->convolve(*sourceTexture, *sourceSampler, layout))
    return false;
  _impl->convolvedSource = &source;
  _impl->convolvedVersion = source.version();
  _impl->convolvedLayout = layout;
  return true;
}

bool PhEnvironmentMap::update(PhGpuTexture &source, PhGpuSampler &sampler,
                              PhEnvironmentLayout layout) {
  _impl->convolvedSource = nullptr;
  return _impl->ensureResources() && _impl->convolve(source, sampler, layout);
}

void PhEnvironmentMap::setDetail(int reflectionWidth, uint32_t samples) {
  _impl->samples = std::max(samples, 1u);
  reflectionWidth = std::max(reflectionWidth, 64);
  if (_impl->reflectionWidth == reflectionWidth)
    return;
  _impl->reflectionWidth = reflectionWidth;
  _impl->light.reset();
  _impl->reflection.reset();
  _impl->dirty = true;
}

bool PhEnvironmentMap::Impl::convolve(PhGpuTexture &sourceTexture,
                                      PhGpuSampler &sourceSampler,
                                      PhEnvironmentLayout layout) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto cb = gs->device()->acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return false;

  // The rotation is applied where the environment is read, not baked in, so the
  // maps survive a turn of the sky without re-convolving.
  const auto gather = [&](PhGpuTexture &from, PhGpuSampler &by,
                          PhEnvironmentLayout fromLayout, PhGpuTexture &to) {
    const int width = static_cast<int>(to.width());
    const int height = static_cast<int>(to.height());
    EnvPrefilterBlock block{};
    block.params[0] = static_cast<float>(static_cast<int32_t>(fromLayout));
    block.params[1] = static_cast<float>(
        gatherCount(from.width(), from.height(), width, height));
    block.params[2] = 1.0f / static_cast<float>(width);
    block.params[3] = 1.0f / static_cast<float>(height);
    return runPass(*cb, *gatherPipeline, from, by, to, 0, block);
  };
  if (!gather(sourceTexture, sourceSampler, layout, *light) ||
      !gather(*light, *sampler, PhEnvironmentLayout::Equirectangular,
              *coarseLight))
    return false;
  cb->generateMipmaps(*light);

  EnvPrefilterBlock irradianceBlock{};
  irradianceBlock.params[0] = static_cast<float>(CoarseWidth);
  irradianceBlock.params[1] = static_cast<float>(CoarseHeight);
  if (!runPass(*cb, *irradiancePipeline, *coarseLight, *sampler, *irradiance, 0,
               irradianceBlock))
    return false;

  // The mip level of the light a texel of the sharpest reflection covers.
  const float sharpest = std::log2(static_cast<float>(lightWidth()) /
                                   static_cast<float>(reflectionWidth));
  for (uint32_t mip = 0; mip < ReflectionMipCount; ++mip) {
    EnvPrefilterBlock block{};
    block.params[0] = static_cast<float>(lightWidth());
    block.params[1] = static_cast<float>(lightWidth() / 2);
    block.source[1] = sharpest + static_cast<float>(mip);
    block.params[2] = ReflectionMipCount > 1
                          ? static_cast<float>(mip) /
                                static_cast<float>(ReflectionMipCount - 1)
                          : 0.0f;
    block.params[3] = static_cast<float>(samples);
    if (!runPass(*cb, *reflectionPipeline, *light, *sampler, *reflection, mip,
                 block))
      return false;
  }

  // Only now is the work on its way to the GPU, in front of whatever is
  // submitted after this returns; nothing may read these maps before.
  if (!cb->submit(/*waitForIdle=*/false))
    return false;

  dirty = false;
  ++convolutions;
  return true;
}

const PhLightAround &PhEnvironmentMap::lightAround(bool live) {
  Impl &own = *_impl;
  if (!isReady() || own.aroundOf == own.convolutions)
    return own.around;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  auto cb = gs && gs->device() ? gs->device()->acquireCommandBuffer() : nullptr;
  if (!cb || !cb->isValid())
    return own.around;
  own.aroundPixels.resize(size_t(IrradianceWidth) * IrradianceHeight * 4);
  // The first has to be there; after it one is much like the one before.
  if (!own.irradiance->download(*cb, own.aroundPixels.data(),
                                live && own.aroundOf > 0))
    return own.around;
  own.aroundOf = own.convolutions;

  Eigen::Vector4d sums[3] = {Eigen::Vector4d::Zero(), Eigen::Vector4d::Zero(),
                             Eigen::Vector4d::Zero()};
  double sky = 0.0;
  for (int y = 0; y < IrradianceHeight; ++y) {
    const float v = (y + 0.5f) / IrradianceHeight;
    // As much sky as a texel of this row stands for.
    const double weight = std::sin(v * std::numbers::pi);
    for (int x = 0; x < IrradianceWidth; ++x) {
      PhVector3f way;
      phEnvUvToDirection({(x + 0.5f) / IrradianceWidth, v},
                         PhEnvironmentLayout::Equirectangular, way);
      const uint16_t *pixel =
          &own.aroundPixels[(size_t(y) * IrradianceWidth + x) * 4];
      // Of so little of the detail as four numbers hold.
      const Eigen::Vector4d part(3.0 * way.x(), 3.0 * way.y(), 3.0 * way.z(),
                                 1.0);
      for (int channel = 0; channel < 3; ++channel)
        sums[channel] += part * (weight * phHalfToFloat(pixel[channel]));
      sky += weight;
    }
  }
  for (int channel = 0; channel < 3; ++channel)
    for (int i = 0; i < 4; ++i)
      own.around.channels[channel][i] =
          static_cast<float>(sums[channel][i] / sky);
  return own.around;
}

void PhEnvironmentMap::invalidate() {
  _impl->gatherPipeline.reset();
  _impl->gatherShader.reset();
  _impl->irradiancePipeline.reset();
  _impl->irradianceShader.reset();
  _impl->reflectionPipeline.reset();
  _impl->reflectionShader.reset();
  _impl->sampler.reset();
  _impl->light.reset();
  _impl->coarseLight.reset();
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
