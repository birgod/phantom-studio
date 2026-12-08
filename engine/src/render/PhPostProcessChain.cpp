#include "render/PhPostProcessChain.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"

#include <algorithm>
#include <cstdint>

// Fragment uniform block — must match tonemap.frag.hlsl ToneMapBlock.
struct ToneMapBlock {
  float params[4];      // x=exposure, y=mode, z=premultiplied output,
                        // w=linear output (a float target)
  float eyeDome[4];     // x=strength, y=radius px, zw=one pixel in uv
  float depthToView[4]; // P22, P23, P32, P33
};
static_assert(sizeof(ToneMapBlock) == 48, "ToneMapBlock must be 48 bytes");

// Fragment uniform block — must match fxaa.frag.hlsl FxaaBlock.
struct FxaaBlock {
  float params[4]; // xy=1/resolution, z=edge threshold, w=minimum threshold
};
static_assert(sizeof(FxaaBlock) == 16, "FxaaBlock must be 16 bytes");

namespace {

// Relative luma contrast that counts as an edge, and the absolute floor below
// which the image is too dark for a contrast ratio to mean anything. FXAA's
// own recommended defaults.
constexpr float FxaaEdgeThreshold = 0.166f;
constexpr float FxaaEdgeThresholdMin = 0.0833f;

} // namespace

struct PhPostProcessChain::Impl {
  // One intermediate for tone mapping to write and FXAA to read. FXAA writes
  // straight to the caller's target, so only one is needed.
  std::unique_ptr<PhGpuTexture> intermediate;
  std::unique_ptr<PhGpuSampler> sampler;

  // Depth is read texel for texel: not every backend filters a depth format.
  std::unique_ptr<PhGpuSampler> depthSampler;
  std::unique_ptr<PhGpuShader> toneMapShader;
  std::shared_ptr<PhGpuPipeline> toneMapPipeline;
  std::unique_ptr<PhGpuShader> eyeDomeShader;
  std::shared_ptr<PhGpuPipeline> eyeDomePipeline;
  std::unique_ptr<PhGpuShader> fxaaShader;
  std::shared_ptr<PhGpuPipeline> fxaaPipeline;

  int width = 0;
  int height = 0;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;

  PhToneMapping toneMapping = PhToneMapping::ACES;
  float exposure = 1.0f;
  bool fxaa = true;

  float eyeDomeStrength = 0.0f;
  float eyeDomeRadius = 1.5f;

  bool ensurePipelines();
  // One fullscreen pass: `source` (and `depth`, when given, at slot 1) in,
  // `target` out, with `block` at fragment uniform slot 0.
  bool runPass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
               PhGpuTexture &source, PhGpuTexture &target, const void *block,
               size_t blockSize, PhGpuTexture *depth = nullptr);
};

bool PhPostProcessChain::Impl::ensurePipelines() {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return false;
  auto *device = gs->getDevice();

  if (!sampler) {
    auto smp = device->newSampler();
    // Linear: FXAA's sub-pixel taps land between texels on purpose.
    smp->setMinFilter(PhGpuSamplerFilter::Linear);
    smp->setMagFilter(PhGpuSamplerFilter::Linear);
    smp->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!smp->create()) {
      PH_LOG_ERROR("PhPostProcessChain: sampler create failed");
      return false;
    }
    sampler = std::move(smp);
  }
  if (!depthSampler) {
    auto smp = device->newSampler();
    smp->setMinFilter(PhGpuSamplerFilter::Nearest);
    smp->setMagFilter(PhGpuSamplerFilter::Nearest);
    smp->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    smp->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!smp->create()) {
      PH_LOG_ERROR("PhPostProcessChain: depth sampler create failed");
      return false;
    }
    depthSampler = std::move(smp);
  }

  auto build = [&](const char *fragPath, uint32_t samplers,
                   std::unique_ptr<PhGpuShader> &outShader,
                   std::shared_ptr<PhGpuPipeline> &outPipeline) {
    if (outPipeline && outPipeline->isValid())
      return true;

    auto shader = device->newShader();
    if (!shader->loadVertexBytecodeFromFile(
            "exe://shader/fullscreen.vert.spv") ||
        !shader->loadFragmentBytecodeFromFile(fragPath)) {
      PH_LOG_ERROR("PhPostProcessChain: failed to load {}", fragPath);
      return false;
    }
    shader->setVertexUniformBufferCount(0);
    shader->setFragmentSamplerCount(samplers);
    shader->setFragmentUniformBufferCount(1);
    if (!shader->create() || !shader->isValid())
      return false;

    PhGpuGraphicsPipelineDesc desc;
    desc.shader = shader.get();
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.colorAttachmentFormats = {format};
    desc.sampleCount = PhGpuSampleCount::Count1;

    auto pipeline = device->newPipeline();
    pipeline->setDescriptor(desc);
    if (!pipeline->create()) {
      PH_LOG_ERROR("PhPostProcessChain: pipeline create failed for {}",
                   fragPath);
      return false;
    }
    outShader = std::move(shader);
    outPipeline = std::move(pipeline);
    return true;
  };

  return build("exe://shader/tonemap.frag.spv", 1, toneMapShader,
               toneMapPipeline) &&
         build("exe://shader/tonemap_edl.frag.spv", 2, eyeDomeShader,
               eyeDomePipeline) &&
         build("exe://shader/fxaa.frag.spv", 1, fxaaShader, fxaaPipeline);
}

bool PhPostProcessChain::Impl::runPass(PhGpuCommandBuffer &cb,
                                       PhGpuPipeline &pipeline,
                                       PhGpuTexture &source,
                                       PhGpuTexture &target, const void *block,
                                       size_t blockSize, PhGpuTexture *depth) {
  PhGpuColorTargetInfo color;
  color.texture = &target;
  // The pass covers every pixel, so there is nothing to preserve underneath.
  color.clear = false;
  color.store = true;

  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;

  cb.bindGraphicsPipeline(pipeline);
  cb.bindFragmentSampler(0, source, *sampler);
  if (depth)
    cb.bindFragmentSampler(1, *depth, *depthSampler);
  cb.pushFragmentUniformData(
      0, PhByteArray(static_cast<const uint8_t *>(block), blockSize));
  cb.draw(3);
  cb.endRenderPass();
  return true;
}

PhPostProcessChain::PhPostProcessChain() : _impl(std::make_unique<Impl>()) {}
PhPostProcessChain::~PhPostProcessChain() = default;

void PhPostProcessChain::setFormat(PhGpuTextureFormat format) {
  if (_impl->format == format)
    return;
  invalidate();
  _impl->format = format;
}

PhGpuTextureFormat PhPostProcessChain::format() const { return _impl->format; }

void PhPostProcessChain::setSize(int width, int height) {
  if (_impl->width == width && _impl->height == height && _impl->intermediate)
    return;

  _impl->intermediate.reset();
  _impl->width = 0;
  _impl->height = 0;
  if (width <= 0 || height <= 0)
    return;

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->getDevice())
    return;

  auto texture = gs->getDevice()->newTexture();
  if (!texture)
    return;
  texture->setType(PhGpuTextureType::Texture2D);
  // Tone mapping has already landed in display range, so the hand-off to FXAA
  // needs no more precision than the target it ends up in.
  texture->setFormat(_impl->format);
  // FXAA samples what tone mapping wrote.
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(width, height);
  texture->setMipLevels(1);
  if (!texture->create())
    return;

  _impl->intermediate = std::move(texture);
  _impl->width = width;
  _impl->height = height;
}

int PhPostProcessChain::width() const { return _impl->width; }
int PhPostProcessChain::height() const { return _impl->height; }

bool PhPostProcessChain::isReady() const {
  return _impl->intermediate && _impl->intermediate->isValid();
}

void PhPostProcessChain::setToneMapping(PhToneMapping mode) {
  _impl->toneMapping = mode;
}
PhToneMapping PhPostProcessChain::getToneMapping() const {
  return _impl->toneMapping;
}

void PhPostProcessChain::setExposure(float exposure) {
  _impl->exposure = exposure;
}
float PhPostProcessChain::getExposure() const { return _impl->exposure; }

void PhPostProcessChain::setFxaaEnabled(bool enabled) { _impl->fxaa = enabled; }
void PhPostProcessChain::setEyeDome(float strength, float radiusPixels) {
  _impl->eyeDomeStrength = std::max(strength, 0.0f);
  _impl->eyeDomeRadius = std::max(radiusPixels, 0.5f);
}
float PhPostProcessChain::getEyeDomeStrength() const {
  return _impl->eyeDomeStrength;
}
bool PhPostProcessChain::getFxaaEnabled() const { return _impl->fxaa; }

bool PhPostProcessChain::render(PhGpuCommandBuffer &cb, PhGpuTexture &hdrSource,
                                PhGpuTexture &ldrTarget, const Depth *depth) {
  if (!_impl->ensurePipelines())
    return false;

  ToneMapBlock tone{};
  tone.params[0] = _impl->exposure;
  tone.params[1] = static_cast<float>(_impl->toneMapping);
  // A float target holds linear light, an RGBA8 one a picture for display.
  tone.params[3] = phHoldsLinearLight(_impl->format) ? 1.0f : 0.0f;

  // Eye-dome lighting rides on tone mapping: the same pass, reading the depth
  // as well.
  PhGpuTexture *eyeDomeDepth = nullptr;
  if (_impl->eyeDomeStrength > 0.0f && depth && depth->texture &&
      hdrSource.width() > 0 && hdrSource.height() > 0) {
    eyeDomeDepth = depth->texture;
    tone.eyeDome[0] = _impl->eyeDomeStrength;
    tone.eyeDome[1] = _impl->eyeDomeRadius;
    tone.eyeDome[2] = 1.0f / static_cast<float>(hdrSource.width());
    tone.eyeDome[3] = 1.0f / static_cast<float>(hdrSource.height());
    const PhMatrix4f &p = depth->projection;
    tone.depthToView[0] = p(2, 2);
    tone.depthToView[1] = p(2, 3);
    tone.depthToView[2] = p(3, 2);
    tone.depthToView[3] = p(3, 3);
  }
  PhGpuPipeline &toneMap =
      eyeDomeDepth ? *_impl->eyeDomePipeline : *_impl->toneMapPipeline;

  // Without FXAA there is one pass, straight into the caller's target, and the
  // intermediate is never touched.
  if (!_impl->fxaa) {
    return _impl->runPass(cb, toneMap, hdrSource, ldrTarget, &tone,
                          sizeof(tone), eyeDomeDepth);
  }

  if (!isReady())
    return false;

  // FXAA filters across edges, and an edge against a transparent hole only
  // filters right premultiplied (see fxaa.frag.hlsl).
  tone.params[2] = 1.0f;
  if (!_impl->runPass(cb, toneMap, hdrSource, *_impl->intermediate, &tone,
                      sizeof(tone), eyeDomeDepth))
    return false;

  FxaaBlock fxaa{};
  fxaa.params[0] = _impl->width > 0 ? 1.0f / _impl->width : 0.0f;
  fxaa.params[1] = _impl->height > 0 ? 1.0f / _impl->height : 0.0f;
  fxaa.params[2] = FxaaEdgeThreshold;
  fxaa.params[3] = FxaaEdgeThresholdMin;
  return _impl->runPass(cb, *_impl->fxaaPipeline, *_impl->intermediate,
                        ldrTarget, &fxaa, sizeof(fxaa));
}

void PhPostProcessChain::invalidate() {
  _impl->toneMapPipeline.reset();
  _impl->toneMapShader.reset();
  _impl->eyeDomePipeline.reset();
  _impl->eyeDomeShader.reset();
  _impl->depthSampler.reset();
  _impl->fxaaPipeline.reset();
  _impl->fxaaShader.reset();
  _impl->sampler.reset();
  _impl->intermediate.reset();
  _impl->width = 0;
  _impl->height = 0;
}
