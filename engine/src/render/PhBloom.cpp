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
#include "render/PhTexturePool.hpp"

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
  float part[4];   // from the uv of the whole picture to the source's: xy
                   // times it, and zw more
};

// Must match bloom_apply.frag.hlsl's ApplyBlock.
struct ApplyBlock {
  float light[4]; // rgb: tint x intensity, w: signal in and out
  int32_t at[4];  // xy: from a pixel of the target to the picture's texel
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

using PhPictureMix::Box;
using PhPictureMix::Size;

Size sizeOf(const PhGpuTexture &texture) {
  return {texture.width(), texture.height()};
}

Box allOf(const PhGpuTexture &texture) {
  return {0, 0, static_cast<int>(texture.width()),
          static_cast<int>(texture.height())};
}

// Where there is light in `to` when that is made from `from` by a filter that
// goes `reach` of its pixels far.
Box spread(const Box &area, Size from, const PhGpuTexture &to, float reach) {
  return PhPictureMix::spread(area, from, sizeOf(to), reach, reach);
}

template <typename Block> PhByteArray bytesOf(const Block &block) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
}

} // namespace

struct PhBloom::Impl {
  // Half the picture, a quarter, ...: each first the bright parts shrunk that
  // far, then with the ones below widened into it.
  std::vector<PhTexturePool::Taken> steps;
  std::unique_ptr<PhGpuSampler> sampler;
  bool samplerWraps = false;

  bool ensure(uint32_t w, uint32_t h, bool wraps);
  bool pass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
            PhGpuTexture &source, PhGpuTexture &target, const BloomBlock &block,
            bool keeps, const Box &area);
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

  uint32_t stepWidth = w, stepHeight = h;
  if (!steps.empty() && steps[0]->isValid() &&
      steps[0]->width() == std::max(w / 2, 1u) &&
      steps[0]->height() == std::max(h / 2, 1u))
    return true;
  steps.clear();
  do {
    stepWidth = std::max(stepWidth / 2, 1u);
    stepHeight = std::max(stepHeight / 2, 1u);
    auto texture = PhTexturePool::take(stepWidth, stepHeight, kLightFormat);
    if (!texture) {
      steps.clear();
      return false;
    }
    steps.push_back(std::move(texture));
  } while (std::min(stepWidth, stepHeight) >= 2 * kSmallest);
  return true;
}

bool PhBloom::Impl::pass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
                         PhGpuTexture &source, PhGpuTexture &target,
                         const BloomBlock &block, bool keeps, const Box &area) {
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clear = !keeps;
  color.clearColor = target.clearColor();
  color.store = true;
  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;
  if (!area.empty()) {
    cb.setScissor({area.x0, area.y0, area.width(), area.height()});
    cb.bindGraphicsPipeline(pipeline);
    cb.bindFragmentSampler(0, source, *sampler);
    cb.pushFragmentUniformData(0, bytesOf(block));
    cb.draw(3);
  }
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
  const Size all = source.all.width ? source.all : sizeOf(picture);
  PhGpuPipeline *bright = stepPipeline(Bright);
  PhGpuPipeline *down = stepPipeline(Down);
  PhGpuPipeline *up = stepPipeline(Up);
  if (!bright || !down || !up ||
      !_impl->ensure(all.width, all.height, source.wraps))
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
  BloomBlock first = blockFor(picture);
  first.part[0] = static_cast<float>(all.width) * first.texel[0];
  first.part[1] = static_cast<float>(all.height) * first.texel[1];
  first.part[2] = -static_cast<float>(source.at.x) * first.texel[0];
  first.part[3] = -static_cast<float>(source.at.y) * first.texel[1];

  // How far bloom.frag.hlsl looks, in pixels of what it reads.
  constexpr float kDownReach = 2.0f, kUpReach = 1.0f;
  auto &steps = _impl->steps;
  // Where there is anything in each.
  std::vector<Box> areas(steps.size());
  for (size_t i = 0; i < steps.size(); ++i) {
    PhGpuTexture &from = i == 0 ? picture : *steps[i - 1];
    if (!source.area || source.wraps)
      areas[i] = allOf(*steps[i]);
    else
      areas[i] = spread(i == 0 ? *source.area : areas[i - 1],
                        i == 0 ? all : sizeOf(from), *steps[i], kDownReach);
    if (!_impl->pass(cb, i == 0 ? *bright : *down, from, *steps[i],
                     i == 0 ? first : blockFor(from), false, areas[i]))
      return nullptr;
  }
  for (size_t i = steps.size() - 1; i > 0; --i) {
    areas[i - 1] = areas[i - 1].with(
        spread(areas[i], sizeOf(*steps[i]), *steps[i - 1], kUpReach));
    if (!_impl->pass(cb, *up, *steps[i], *steps[i - 1], blockFor(*steps[i]),
                     true, areas[i - 1]))
      return nullptr;
  }
  if (source.area)
    *source.area = areas[0];
  return steps[0].get();
}

bool PhBloom::apply(PhGpuCommandBuffer &cb, PhGpuTexture &picture,
                    PhGpuTexture &target, const PhBloomSettings &settings,
                    Box *area, PhPictureMix::Corner at) {
  PhGpuPipeline *pipeline = applyPipeline(target.format());
  Box lit = area ? *area : allOf(target);
  PhGpuTexture *light = pipeline ? render(cb,
                                          {.texture = &picture,
                                           .area = &lit,
                                           .all = sizeOf(target),
                                           .at = at},
                                          settings)
                                 : nullptr;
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
  const Box seen = (area ? *area : allOf(target))
                       .with(spread(lit, sizeOf(*light), target, 0.0f));
  if (!seen.empty())
    cb.setScissor({seen.x0, seen.y0, seen.width(), seen.height()});
  if (area)
    *area = seen;
  ApplyBlock block{};
  block.light[0] = settings.tint.r * settings.intensity;
  block.light[1] = settings.tint.g * settings.intensity;
  block.light[2] = settings.tint.b * settings.intensity;
  block.light[3] = phHoldsLinearLight(target.format()) ? 0.0f : 1.0f;
  block.at[0] = -at.x;
  block.at[1] = -at.y;
  cb.bindGraphicsPipeline(*pipeline);
  cb.bindFragmentSampler(0, picture, *_impl->sampler);
  cb.bindFragmentSampler(1, *light, *_impl->sampler);
  cb.pushFragmentUniformData(0, bytesOf(block));
  cb.draw(3);
  cb.endRenderPass();
  // For the next picture that glows.
  _impl->steps.clear();
  return true;
}
