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
#include "render/PhBloom.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <utility>

// Fragment uniform block — must match tonemap.frag.hlsl ToneMapBlock.
struct ToneMapBlock {
  float params[4];      // x=exposure, y=mode, z=premultiplied output,
                        // w=linear output (a float target)
  float eyeDome[4];     // x=strength, y=radius px, zw=one pixel in uv
  float depthToView[4]; // P22, P23, P32, P33
  // From here on only with PH_TONEMAP_EFFECTS.
  float bloom[4];       // rgb: tint x intensity, 0 without
  float grade[3][4];    // correction matrix: xyz coefficients, w offset
  float gradeParams[4]; // x: 1 / gamma, y: table amount, z: 1 = grade
  float lutGrid[4];     // x: table size, y: tile columns, z: tile rows
  float viewGrid[4];    // the same of the view transform; x: 0 without
  float viewOutput[4];  // x: PhColorTransfer, y: PhColorPrimaries
};
static_assert(sizeof(ToneMapBlock) == 176, "ToneMapBlock must be 176 bytes");

// Fragment uniform block — must match fxaa.frag.hlsl FxaaBlock.
struct FxaaBlock {
  float params[4]; // xy=1/resolution, z=edge threshold, w=minimum threshold
  float output[4]; // x=1 leaves the result premultiplied
};
static_assert(sizeof(FxaaBlock) == 32, "FxaaBlock must be 32 bytes");

// Fragment uniform block — must match lens_effects.frag.hlsl LensBlock.
struct LensBlock {
  float shape[4]; // x: vignette, y: its softness, z: aberration, w: 1 = linear
  float grain[4]; // x: amount, yz: grains across and down, w: seed
};

namespace {

// Relative luma contrast that counts as an edge, and the absolute floor below
// which the image is too dark for a contrast ratio to mean anything. FXAA's
// own recommended defaults.
constexpr float FxaaEdgeThreshold = 0.166f;
constexpr float FxaaEdgeThresholdMin = 0.0833f;

// How often film is a different piece of film.
constexpr double GrainPerSecond = 24.0;

bool changesAnything(const PhLensEffectsSettings &lens) {
  return lens.vignette > 0.0f || lens.chromaticAberration > 0.0f ||
         lens.grain > 0.0f;
}

// The table's texture once it can be bound; until then the grade is without it.
PhGpuTexture *lookupTexture(const PhColorGradingSettings &grading) {
  return grading.lut && grading.lutAmount > 0.0f ? grading.lut->gpuTexture()
                                                 : nullptr;
}

// Where a table's entries are in its texture, as phColorLutTaps takes it.
void setGrid(float (&out)[4], const PhColorLut &lut) {
  const PhColorLut::Layout grid = lut.layout();
  out[0] = static_cast<float>(grid.size);
  out[1] = static_cast<float>(grid.columns);
  out[2] = static_cast<float>(grid.rows);
}

} // namespace

struct PhPostProcessChain::Impl {
  // What a pass writes for the next to read; the last writes straight to the
  // caller's target. The second is only made for a chain of three.
  std::unique_ptr<PhGpuTexture> intermediate;
  std::unique_ptr<PhGpuTexture> second;
  std::unique_ptr<PhGpuSampler> sampler;

  // Depth is read texel for texel: not every backend filters a depth format.
  std::unique_ptr<PhGpuSampler> depthSampler;
  std::unique_ptr<PhGpuShader> toneMapShader;
  std::shared_ptr<PhGpuPipeline> toneMapPipeline;
  std::unique_ptr<PhGpuShader> eyeDomeShader;
  std::shared_ptr<PhGpuPipeline> eyeDomePipeline;
  std::unique_ptr<PhGpuShader> fxaaShader;
  std::shared_ptr<PhGpuPipeline> fxaaPipeline;
  // Made when first asked for: most pictures never do.
  std::unique_ptr<PhGpuShader> effectsShader;
  std::shared_ptr<PhGpuPipeline> effectsPipeline;
  std::unique_ptr<PhGpuShader> lensShader;
  std::shared_ptr<PhGpuPipeline> lensPipeline;
  std::unique_ptr<PhBloom> bloom;

  int width = 0;
  int height = 0;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA8;

  PhToneMapping toneMapping = PhToneMapping::ACES;
  float exposure = 1.0f;
  bool fxaa = true;

  float eyeDomeStrength = 0.0f;
  float eyeDomeRadius = 1.5f;
  PhPostEffects effects;
  bool wraps = false;

  struct Binding {
    PhGpuTexture *texture;
    PhGpuSampler *sampler;
  };

  bool ensurePipelines();
  bool build(const char *fragPath, uint32_t samplers,
             std::unique_ptr<PhGpuShader> &outShader,
             std::shared_ptr<PhGpuPipeline> &outPipeline);
  std::unique_ptr<PhGpuTexture> newIntermediate(int width, int height) const;
  // One fullscreen pass: `sources` in, from slot 0, `target` out, with `block`
  // at fragment uniform slot 0.
  bool runPass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
               std::initializer_list<Binding> sources, PhGpuTexture &target,
               const void *block, size_t blockSize);
};

bool PhPostProcessChain::Impl::build(
    const char *fragPath, uint32_t samplers,
    std::unique_ptr<PhGpuShader> &outShader,
    std::shared_ptr<PhGpuPipeline> &outPipeline) {
  if (outPipeline && outPipeline->isValid())
    return true;
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  auto shader = device->newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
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
    PH_LOG_ERROR("PhPostProcessChain: pipeline create failed for {}", fragPath);
    return false;
  }
  outShader = std::move(shader);
  outPipeline = std::move(pipeline);
  return true;
}

bool PhPostProcessChain::Impl::ensurePipelines() {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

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

  return build("exe://shader/tonemap.frag.spv", 1, toneMapShader,
               toneMapPipeline) &&
         build("exe://shader/tonemap_edl.frag.spv", 2, eyeDomeShader,
               eyeDomePipeline) &&
         build("exe://shader/fxaa.frag.spv", 1, fxaaShader, fxaaPipeline);
}

std::unique_ptr<PhGpuTexture>
PhPostProcessChain::Impl::newIntermediate(int width, int height) const {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  auto texture = gs->device()->newTexture();
  if (!texture)
    return nullptr;
  texture->setType(PhGpuTextureType::Texture2D);
  // Tone mapping has already landed in display range, so the hand-off to the
  // next pass needs no more precision than the target it ends up in.
  texture->setFormat(format);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(width, height);
  texture->setMipLevels(1);
  if (!texture->create())
    return nullptr;
  return texture;
}

bool PhPostProcessChain::Impl::runPass(PhGpuCommandBuffer &cb,
                                       PhGpuPipeline &pipeline,
                                       std::initializer_list<Binding> sources,
                                       PhGpuTexture &target, const void *block,
                                       size_t blockSize) {
  PhGpuColorTargetInfo color;
  color.texture = &target;
  // The pass covers every pixel, so there is nothing to preserve underneath.
  color.clear = false;
  color.store = true;

  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;

  cb.bindGraphicsPipeline(pipeline);
  uint32_t slot = 0;
  for (const Binding &source : sources)
    cb.bindFragmentSampler(slot++, *source.texture, *source.sampler);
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
  _impl->second.reset();
  _impl->width = 0;
  _impl->height = 0;
  if (width <= 0 || height <= 0)
    return;

  auto texture = _impl->newIntermediate(width, height);
  if (!texture)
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
PhToneMapping PhPostProcessChain::toneMapping() const {
  return _impl->toneMapping;
}

void PhPostProcessChain::setExposure(float exposure) {
  _impl->exposure = exposure;
}
float PhPostProcessChain::exposure() const { return _impl->exposure; }

void PhPostProcessChain::setFxaaEnabled(bool enabled) { _impl->fxaa = enabled; }
void PhPostProcessChain::setEyeDome(float strength, float radiusPixels) {
  _impl->eyeDomeStrength = std::max(strength, 0.0f);
  _impl->eyeDomeRadius = std::max(radiusPixels, 0.5f);
}
float PhPostProcessChain::eyeDomeStrength() const {
  return _impl->eyeDomeStrength;
}
bool PhPostProcessChain::fxaaEnabled() const { return _impl->fxaa; }

void PhPostProcessChain::setEffects(PhPostEffects effects) {
  _impl->effects = std::move(effects);
  // Its textures are a third of the picture again.
  if (!_impl->effects.bloom)
    _impl->bloom.reset();
}

const PhPostEffects &PhPostProcessChain::effects() const {
  return _impl->effects;
}

void PhPostProcessChain::setWraps(bool wraps) { _impl->wraps = wraps; }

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

  const PhPostEffects &effects = _impl->effects;
  PhGpuTexture *light = nullptr;
  if (effects.bloom && effects.bloom->intensity > 0.0f) {
    if (!_impl->bloom)
      _impl->bloom = std::make_unique<PhBloom>();
    light = _impl->bloom->render(cb,
                                 {.texture = &hdrSource,
                                  .exposure = _impl->exposure,
                                  .wraps = _impl->wraps},
                                 *effects.bloom);
  }
  if (light) {
    const PhColor &tint = effects.bloom->tint;
    tone.bloom[0] = tint.r * effects.bloom->intensity;
    tone.bloom[1] = tint.g * effects.bloom->intensity;
    tone.bloom[2] = tint.b * effects.bloom->intensity;
  }
  PhGpuTexture *table =
      effects.grading ? lookupTexture(*effects.grading) : nullptr;
  const bool grades =
      effects.grading && (table || !effects.grading->adjust.isIdentity());
  if (grades) {
    const PhColorAdjust::Matrix matrix = effects.grading->adjust.matrix();
    std::memcpy(tone.grade, matrix.rows, sizeof(tone.grade));
    tone.gradeParams[0] = effects.grading->adjust.gammaExponent();
    tone.gradeParams[2] = 1.0f;
    if (table) {
      tone.gradeParams[1] = std::min(effects.grading->lutAmount, 1.0f);
      setGrid(tone.lutGrid, effects.grading->lut->lut);
    }
  }
  PhGpuTexture *view = effects.viewTransform && effects.viewTransform->table
                           ? effects.viewTransform->table->gpuTexture()
                           : nullptr;
  if (view) {
    const PhColorSpace &output = effects.viewTransform->output;
    setGrid(tone.viewGrid, effects.viewTransform->table->lut);
    tone.viewOutput[0] = static_cast<float>(output.transfer);
    tone.viewOutput[1] = static_cast<float>(output.primaries);
  }

  auto toneMapInto = [&](PhGpuTexture &target) {
    PhGpuSampler *linear = _impl->sampler.get();
    PhGpuSampler *nearest = _impl->depthSampler.get();
    if (light || grades || view) {
      // One shader for every combination: what is not there is bound to the
      // picture and weighed at nothing.
      if (!_impl->build("exe://shader/tonemap_effects.frag.spv", 5,
                        _impl->effectsShader, _impl->effectsPipeline))
        return false;
      return _impl->runPass(
          cb, *_impl->effectsPipeline,
          {{&hdrSource, linear},
           {eyeDomeDepth ? eyeDomeDepth : &hdrSource, nearest},
           {light ? light : &hdrSource,
            light ? _impl->bloom->sampler() : linear},
           {table ? table : &hdrSource, linear},
           {view ? view : &hdrSource, linear}},
          target, &tone, sizeof(tone));
    }
    if (eyeDomeDepth)
      return _impl->runPass(cb, *_impl->eyeDomePipeline,
                            {{&hdrSource, linear}, {eyeDomeDepth, nearest}},
                            target, &tone, sizeof(tone));
    return _impl->runPass(cb, *_impl->toneMapPipeline, {{&hdrSource, linear}},
                          target, &tone, sizeof(tone));
  };

  const bool lens = effects.lens && changesAnything(*effects.lens);

  // On its own, tone mapping goes straight into the caller's target and the
  // intermediate is never touched.
  if (!_impl->fxaa && !lens)
    return toneMapInto(ldrTarget);

  if (!isReady())
    return false;

  // What follows filters across edges, and an edge against a transparent hole
  // only filters right premultiplied (see fxaa.frag.hlsl).
  tone.params[2] = 1.0f;
  if (!toneMapInto(*_impl->intermediate))
    return false;
  PhGpuTexture *picture = _impl->intermediate.get();

  if (_impl->fxaa) {
    if (lens && !_impl->second)
      _impl->second = _impl->newIntermediate(_impl->width, _impl->height);
    if (lens && !_impl->second)
      return false;
    PhGpuTexture &target = lens ? *_impl->second : ldrTarget;
    FxaaBlock fxaa{};
    fxaa.params[0] = _impl->width > 0 ? 1.0f / _impl->width : 0.0f;
    fxaa.params[1] = _impl->height > 0 ? 1.0f / _impl->height : 0.0f;
    fxaa.params[2] = FxaaEdgeThreshold;
    fxaa.params[3] = FxaaEdgeThresholdMin;
    fxaa.output[0] = lens ? 1.0f : 0.0f;
    if (!_impl->runPass(cb, *_impl->fxaaPipeline,
                        {{picture, _impl->sampler.get()}}, target, &fxaa,
                        sizeof(fxaa)))
      return false;
    picture = &target;
  }
  if (!lens)
    return true;

  if (!_impl->build("exe://shader/lens_effects.frag.spv", 1, _impl->lensShader,
                    _impl->lensPipeline))
    return false;
  const PhLensEffectsSettings &settings = *effects.lens;
  LensBlock block{};
  block.shape[0] = std::clamp(settings.vignette, 0.0f, 1.0f);
  block.shape[1] = std::clamp(settings.vignetteSoftness, 0.0f, 1.0f);
  block.shape[2] = std::max(settings.chromaticAberration, 0.0f);
  block.shape[3] = tone.params[3];
  block.grain[0] = std::max(settings.grain, 0.0f);
  const float down = 1080.0f / std::max(settings.grainSize, 0.1f);
  block.grain[1] = down * _impl->width / static_cast<float>(_impl->height);
  block.grain[2] = down;
  // Whole numbers a float holds exactly, so that a seed is never two frames'.
  block.grain[3] = static_cast<float>(
      static_cast<int64_t>(std::floor(settings.time * GrainPerSecond)) &
      0xffff);
  return _impl->runPass(cb, *_impl->lensPipeline,
                        {{picture, _impl->sampler.get()}}, ldrTarget, &block,
                        sizeof(block));
}

void PhPostProcessChain::invalidate() {
  _impl->toneMapPipeline.reset();
  _impl->toneMapShader.reset();
  _impl->eyeDomePipeline.reset();
  _impl->eyeDomeShader.reset();
  _impl->depthSampler.reset();
  _impl->fxaaPipeline.reset();
  _impl->fxaaShader.reset();
  _impl->effectsPipeline.reset();
  _impl->effectsShader.reset();
  _impl->lensPipeline.reset();
  _impl->lensShader.reset();
  _impl->bloom.reset();
  _impl->sampler.reset();
  _impl->intermediate.reset();
  _impl->second.reset();
  _impl->width = 0;
  _impl->height = 0;
}
