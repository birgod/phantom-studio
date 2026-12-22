#include "render/PhBloom.hpp"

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

#include <algorithm>
#include <cstdint>
#include <mutex>
#include <utility>
#include <vector>

namespace {

constexpr PhGpuTextureFormat kLightFormat = PhGpuTextureFormat::RGBA16F;
// The shortest side of the smallest step, in pixels.
constexpr int kSmallest = 4;

// Must match bloom.frag.hlsl's BloomBlock.
struct BloomBlock {
  float texel[4];  // xy: one source texel in uv, z: exposure, w: signal in
  float params[4]; // x: threshold, y: knee, z: how much of the step below
};

// Must match bloom_apply.frag.hlsl's ApplyBlock.
struct ApplyBlock {
  float light[4]; // rgb: tint x intensity, w: signal in and out
};

enum Step { Bright, Down, Up, StepCount };

// For the whole process. Dropped at device teardown, which it outlives.
struct BloomCache {
  std::mutex mutex;
  std::unique_ptr<PhGpuShader> shaders[StepCount];
  std::unique_ptr<PhGpuPipeline> pipelines[StepCount];
  std::unique_ptr<PhGpuShader> applyShader;
  std::vector<std::pair<PhGpuTextureFormat, std::unique_ptr<PhGpuPipeline>>>
      applyPipelines;
  PhGpuServer *teardownServer = nullptr;
};

BloomCache &bloomCache() {
  static BloomCache cache;
  return cache;
}

PhGpuDevice *deviceFor(BloomCache &cache) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  if (cache.teardownServer != gs) {
    cache.teardownServer = gs;
    gs->addDeviceTeardownHandler([] {
      auto &cache = bloomCache();
      std::lock_guard lock(cache.mutex);
      for (auto &pipeline : cache.pipelines)
        pipeline.reset();
      for (auto &shader : cache.shaders)
        shader.reset();
      cache.applyPipelines.clear();
      cache.applyShader.reset();
      cache.teardownServer = nullptr;
    });
  }
  return gs->device();
}

std::unique_ptr<PhGpuShader> makeShader(PhGpuDevice &device, const char *path,
                                        uint32_t samplers) {
  auto shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(path)) {
    PH_LOG_ERROR("PhBloom: failed to load {}", path);
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(samplers);
  shader->setFragmentUniformBufferCount(1);
  if (!shader->create() || !shader->isValid())
    return nullptr;
  return shader;
}

std::unique_ptr<PhGpuPipeline> makePipeline(PhGpuDevice &device,
                                            PhGpuShader &shader,
                                            PhGpuTextureFormat format,
                                            bool mixes) {
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = &shader;
  desc.colorAttachmentFormats = {format};
  if (mixes) {
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  }
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhBloom: pipeline create failed");
    return nullptr;
  }
  return pipeline;
}

PhGpuPipeline *stepPipeline(Step step) {
  static constexpr const char *kPaths[StepCount] = {
      "exe://shader/bloom_bright.frag.spv", "exe://shader/bloom_down.frag.spv",
      "exe://shader/bloom_up.frag.spv"};
  auto &cache = bloomCache();
  std::lock_guard lock(cache.mutex);
  if (cache.pipelines[step])
    return cache.pipelines[step].get();
  auto *device = deviceFor(cache);
  if (!device)
    return nullptr;
  if (!cache.shaders[step])
    cache.shaders[step] = makeShader(*device, kPaths[step], 1);
  if (cache.shaders[step])
    cache.pipelines[step] =
        makePipeline(*device, *cache.shaders[step], kLightFormat, step == Up);
  return cache.pipelines[step].get();
}

PhGpuPipeline *applyPipeline(PhGpuTextureFormat format) {
  auto &cache = bloomCache();
  std::lock_guard lock(cache.mutex);
  for (const auto &[built, pipeline] : cache.applyPipelines)
    if (built == format)
      return pipeline.get();
  auto *device = deviceFor(cache);
  if (!device)
    return nullptr;
  if (!cache.applyShader)
    cache.applyShader =
        makeShader(*device, "exe://shader/bloom_apply.frag.spv", 2);
  if (!cache.applyShader)
    return nullptr;
  auto pipeline = makePipeline(*device, *cache.applyShader, format, false);
  if (!pipeline)
    return nullptr;
  cache.applyPipelines.emplace_back(format, std::move(pipeline));
  return cache.applyPipelines.back().second.get();
}

template <typename Block> PhByteArray bytesOf(const Block &block) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
}

} // namespace

struct PhBloom::Impl {
  // Half the picture, a quarter, ...: each first the bright parts shrunk that
  // far, then with the ones below widened into it.
  std::vector<std::unique_ptr<PhGpuTexture>> steps;
  uint32_t width = 0;
  uint32_t height = 0;
  std::unique_ptr<PhGpuSampler> sampler;
  bool samplerWraps = false;

  bool ensure(uint32_t w, uint32_t h, bool wraps);
  bool pass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
            PhGpuTexture &source, PhGpuTexture &target, const BloomBlock &block,
            bool keeps);
};

bool PhBloom::Impl::ensure(uint32_t w, uint32_t h, bool wraps) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return false;
  auto *device = gs->device();

  if (!sampler || samplerWraps != wraps) {
    auto made = device->newSampler();
    made->setMinFilter(PhGpuSamplerFilter::Linear);
    made->setMagFilter(PhGpuSamplerFilter::Linear);
    made->setAddressModeU(wraps ? PhGpuSamplerAddressMode::Repeat
                                : PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!made->create())
      return false;
    sampler = std::move(made);
    samplerWraps = wraps;
  }

  if (!steps.empty() && width == w && height == h)
    return true;
  steps.clear();
  uint32_t stepWidth = w, stepHeight = h;
  do {
    stepWidth = std::max(stepWidth / 2, 1u);
    stepHeight = std::max(stepHeight / 2, 1u);
    auto texture = device->newTexture();
    texture->setType(PhGpuTextureType::Texture2D);
    texture->setFormat(kLightFormat);
    texture->setUsage(PhGpuTextureUsage::ColorTarget |
                      PhGpuTextureUsage::Sampler);
    texture->setSize(stepWidth, stepHeight);
    texture->setMipLevels(1);
    if (!texture->create()) {
      steps.clear();
      return false;
    }
    steps.push_back(std::move(texture));
  } while (std::min(stepWidth, stepHeight) >= 2 * kSmallest);
  width = w;
  height = h;
  return true;
}

bool PhBloom::Impl::pass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
                         PhGpuTexture &source, PhGpuTexture &target,
                         const BloomBlock &block, bool keeps) {
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clear = !keeps;
  color.clearColor = target.clearColor();
  color.store = true;
  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;
  cb.bindGraphicsPipeline(pipeline);
  cb.bindFragmentSampler(0, source, *sampler);
  cb.pushFragmentUniformData(0, bytesOf(block));
  cb.draw(3);
  cb.endRenderPass();
  return true;
}

PhBloom::PhBloom() : _impl(std::make_unique<Impl>()) {}
PhBloom::~PhBloom() = default;

PhGpuSampler *PhBloom::sampler() const { return _impl->sampler.get(); }

PhGpuTexture *PhBloom::render(PhGpuCommandBuffer &cb, const Source &source,
                              const PhBloomSettings &settings) {
  if (!source.texture || !source.texture->isValid())
    return nullptr;
  PhGpuTexture &picture = *source.texture;
  PhGpuPipeline *bright = stepPipeline(Bright);
  PhGpuPipeline *down = stepPipeline(Down);
  PhGpuPipeline *up = stepPipeline(Up);
  if (!bright || !down || !up ||
      !_impl->ensure(picture.width(), picture.height(), source.wraps))
    return nullptr;

  auto blockFor = [&](const PhGpuTexture &from) {
    BloomBlock block{};
    block.texel[0] = 1.0f / static_cast<float>(from.width());
    block.texel[1] = 1.0f / static_cast<float>(from.height());
    block.texel[2] = source.exposure;
    block.texel[3] = phHoldsLinearLight(from.format()) ? 0.0f : 1.0f;
    block.params[0] = std::max(settings.threshold, 0.0f);
    block.params[1] =
        block.params[0] * std::clamp(settings.softKnee, 0.0f, 1.0f);
    // Never all of one step or the other: at either end the light would be a
    // single blurred size, which shows as a hard-edged disc.
    block.params[2] = 0.05f + 0.9f * std::clamp(settings.radius, 0.0f, 1.0f);
    return block;
  };

  auto &steps = _impl->steps;
  if (!_impl->pass(cb, *bright, picture, *steps[0], blockFor(picture), false))
    return nullptr;
  for (size_t i = 1; i < steps.size(); ++i)
    if (!_impl->pass(cb, *down, *steps[i - 1], *steps[i],
                     blockFor(*steps[i - 1]), false))
      return nullptr;
  for (size_t i = steps.size() - 1; i > 0; --i)
    if (!_impl->pass(cb, *up, *steps[i], *steps[i - 1], blockFor(*steps[i]),
                     true))
      return nullptr;
  return steps[0].get();
}

bool PhBloom::apply(PhGpuCommandBuffer &cb, PhGpuTexture &picture,
                    PhGpuTexture &target, const PhBloomSettings &settings) {
  PhGpuPipeline *pipeline = applyPipeline(target.format());
  PhGpuTexture *light =
      pipeline ? render(cb, {.texture = &picture}, settings) : nullptr;
  if (!light)
    return false;

  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clear = true;
  color.clearColor = target.clearColor();
  color.store = true;
  // As PhLayerRenderTarget::render: an output may still be reading the last.
  color.cycle = true;
  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;
  ApplyBlock block{};
  block.light[0] = settings.tint.r * settings.intensity;
  block.light[1] = settings.tint.g * settings.intensity;
  block.light[2] = settings.tint.b * settings.intensity;
  block.light[3] = phHoldsLinearLight(target.format()) ? 0.0f : 1.0f;
  cb.bindGraphicsPipeline(*pipeline);
  cb.bindFragmentSampler(0, picture, *_impl->sampler);
  cb.bindFragmentSampler(1, *light, *_impl->sampler);
  cb.pushFragmentUniformData(0, bytesOf(block));
  cb.draw(3);
  cb.endRenderPass();
  return true;
}
