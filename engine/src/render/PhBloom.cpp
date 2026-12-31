#include "render/PhBloom.hpp"

#include "PhEngine.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhTargetTerms.hpp"
#include "render/PhTexturePool.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <mutex>
#include <numbers>
#include <span>
#include <utility>
#include <vector>

namespace {

constexpr PhGpuTextureFormat kLightFormat = PhGpuTextureFormat::RGBA16F;
// The shortest side of the smallest step, in pixels.
constexpr int kSmallest = 4;
// The step that shows the light away from where it comes from: an eighth.
constexpr size_t kWide = 2;
// How far bloom.frag.hlsl looks, in pixels of what it reads.
constexpr float kDownReach = 2.0f, kUpReach = 1.0f;

// Must match bloom.frag.hlsl's BloomBlock.
struct BloomBlock {
  float texel[4];  // xy: one source texel in uv, z: exposure, w: signal in
  float params[4]; // x: threshold, y: knee, z: how much of the step below
  float part[4];   // from the uv of the whole picture to the source's: xy
                   // times it, and zw more. Of Wide: rgb: how much of the
                   // light, w: signal out
};

// Must match bloom_apply.frag.hlsl's ApplyBlock.
struct ApplyBlock {
  float light[4]; // rgb: tint x intensity, w: signal in and out
  int32_t at[4];  // xy: from a pixel of the target to the picture's texel
  float part[4];  // from the uv of the target to the light's: xy times it, and
                  // zw more
};

// Must match bloom_lens.frag.hlsl's LensLightBlock.
struct LensLightBlock {
  float shape[4]; // see each step there
  float more[4];
};

enum Step { Bright, Down, Up, Wide, Flare, Ray, RayEnd, Whole, StepCount };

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

enum class Laid { Instead, Mixed, Added };

std::unique_ptr<PhGpuPipeline> makePipeline(PhGpuDevice &device,
                                            PhGpuShader &shader,
                                            PhGpuTextureFormat format,
                                            Laid laid) {
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = &shader;
  desc.colorAttachmentFormats = {format};
  if (laid != Laid::Instead) {
    desc.blendEnable = true;
    desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
    desc.dstColorBlendFactor = laid == Laid::Added
                                   ? PhGpuBlendFactor::One
                                   : PhGpuBlendFactor::OneMinusSrcAlpha;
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
  struct Made {
    const char *path;
    uint32_t samplers;
    Laid laid;
  };
  static constexpr Made kSteps[StepCount] = {
      {"exe://shader/bloom_bright.frag.spv", 1, Laid::Instead},
      {"exe://shader/bloom_down.frag.spv", 1, Laid::Instead},
      {"exe://shader/bloom_up.frag.spv", 1, Laid::Mixed},
      {"exe://shader/bloom_wide.frag.spv", 1, Laid::Instead},
      {"exe://shader/bloom_flare.frag.spv", 1, Laid::Instead},
      {"exe://shader/bloom_ray.frag.spv", 1, Laid::Instead},
      {"exe://shader/bloom_ray.frag.spv", 1, Laid::Added},
      {"exe://shader/bloom_whole.frag.spv", 3, Laid::Instead}};
  const Made &made = kSteps[step];
  auto &cache = bloomCache();
  std::lock_guard lock(cache.mutex);
  if (cache.pipelines[step])
    return cache.pipelines[step].get();
  auto *device = deviceFor(cache);
  if (!device)
    return nullptr;
  if (!cache.shaders[step])
    cache.shaders[step] = makeShader(*device, made.path, made.samplers);
  if (cache.shaders[step])
    cache.pipelines[step] =
        makePipeline(*device, *cache.shaders[step], kLightFormat, made.laid);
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
  auto pipeline =
      makePipeline(*device, *cache.applyShader, format, Laid::Instead);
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

Size halfOf(Size size) {
  return {std::max(size.width / 2, 1u), std::max(size.height / 2, 1u)};
}

// What of a picture is read for `area` of another by one that looks `reach` of
// its pixels around.
Box readFor(const Box &area, Size of, Size from, float reach) {
  const auto side = [&](int first, int last, uint32_t size, uint32_t in) {
    const double scale = static_cast<double>(in) / size;
    return std::pair(
        std::max(static_cast<int>(std::floor(first * scale - reach)) - 1, 0),
        std::min(static_cast<int>(std::ceil(last * scale + reach)) + 1,
                 static_cast<int>(in)));
  };
  const auto [x0, x1] = side(area.x0, area.x1, of.width, from.width);
  const auto [y0, y1] = side(area.y0, area.y1, of.height, from.height);
  return {x0, y0, x1, y1};
}

template <typename Block> std::span<const uint8_t> bytesOf(const Block &block) {
  return {reinterpret_cast<const uint8_t *>(&block), sizeof(block)};
}

} // namespace

struct PhBloom::Impl {
  // Half the picture, a quarter, ...: each first the bright parts shrunk that
  // far, then with the ones below widened into it.
  std::vector<PhTexturePool::Taken> steps;
  // A lens's: what its light goes through on the way, a quarter of the picture,
  // and all of the light, as large as the first step. None without one.
  PhTexturePool::Taken flares;
  PhTexturePool::Taken rays[2];
  PhTexturePool::Taken whole;
  std::unique_ptr<PhGpuSampler> sampler;
  bool samplerWraps = false;

  bool ensure(uint32_t w, uint32_t h, bool wraps);
  bool ensureLens();
  void dropLens();
  // From the bright parts, before they are widened.
  bool lensLight(PhGpuCommandBuffer &cb, const PhBloomSettings &settings);
  // All the light there is, with a lens's, once they are.
  bool addUp(PhGpuCommandBuffer &cb, const PhBloomSettings &settings);
  bool lensPass(PhGpuCommandBuffer &cb, Step step,
                std::initializer_list<PhGpuTexture *> sources,
                PhGpuTexture &target, const LensLightBlock &block,
                bool keeps = false);
  bool pass(PhGpuCommandBuffer &cb, PhGpuPipeline &pipeline,
            PhGpuTexture &source, PhGpuTexture &target, const BloomBlock &block,
            bool keeps, const Box &area);

  PhGpuTexture *render(PhGpuCommandBuffer &cb, const Source &source,
                       const PhBloomSettings &settings, Glow *glow);
  bool apply(PhGpuCommandBuffer &cb, const Part &picture, const Part &target,
             Size all, PhGpuTexture &light, const PhBloomSettings &settings,
             const Box &seen);
  bool makeWide(PhGpuCommandBuffer &cb, Size all, const Box &area,
                const PhBloomSettings &settings, BloomBlock block, Glow &glow);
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

  Size step{w, h};
  if (!steps.empty() && steps[0]->isValid() &&
      steps[0]->width() == halfOf(step).width &&
      steps[0]->height() == halfOf(step).height)
    return true;
  steps.clear();
  do {
    step = halfOf(step);
    auto texture = PhTexturePool::take(step.width, step.height, kLightFormat);
    if (!texture) {
      steps.clear();
      return false;
    }
    steps.push_back(std::move(texture));
  } while (std::min(step.width, step.height) >= 2 * kSmallest);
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

void PhBloom::Impl::dropLens() {
  flares.reset();
  rays[0].reset();
  rays[1].reset();
  whole.reset();
}

bool PhBloom::Impl::ensureLens() {
  if (whole && whole->isValid() && whole->width() == steps[0]->width() &&
      whole->height() == steps[0]->height())
    return true;
  dropLens();
  const auto like = [](const PhGpuTexture &step) {
    return PhTexturePool::take(step.width(), step.height(), kLightFormat);
  };
  const PhGpuTexture &quarter = *steps[std::min<size_t>(1, steps.size() - 1)];
  flares = like(quarter);
  rays[0] = like(quarter);
  rays[1] = like(quarter);
  if (flares && rays[0] && rays[1])
    whole = like(*steps[0]);
  return whole != nullptr;
}

bool PhBloom::Impl::lensPass(PhGpuCommandBuffer &cb, Step step,
                             std::initializer_list<PhGpuTexture *> sources,
                             PhGpuTexture &target, const LensLightBlock &block,
                             bool keeps) {
  PhGpuPipeline *pipeline = stepPipeline(step);
  if (!pipeline)
    return false;
  PhGpuColorTargetInfo color;
  color.texture = &target;
  color.clear = !keeps;
  color.clearColor = target.clearColor();
  color.store = true;
  if (!cb.beginRenderPass(&color, 1, nullptr))
    return false;
  cb.bindGraphicsPipeline(*pipeline);
  uint32_t slot = 0;
  for (PhGpuTexture *source : sources)
    cb.bindFragmentSampler(slot++, *source, *sampler);
  cb.pushFragmentUniformData(0, bytesOf(block));
  cb.draw(3);
  cb.endRenderPass();
  return true;
}

bool PhBloom::Impl::lensLight(PhGpuCommandBuffer &cb,
                              const PhBloomSettings &settings) {
  PhGpuTexture &bright = *steps[std::min<size_t>(1, steps.size() - 1)];
  const auto across = static_cast<float>(flares->width());
  const auto down = static_cast<float>(flares->height());

  // First, for it clears what the rays are added to. Of a smaller step: what a
  // lens mirrors within itself is out of focus.
  const bool flare = settings.flare > 0.0f;
  LensLightBlock block{};
  block.shape[0] = std::max(settings.flare, 0.0f);
  block.shape[1] =
      static_cast<float>(flare ? std::clamp(settings.flareGhosts, 0, 8) : 0);
  block.shape[2] = std::clamp(settings.flareSpacing, 0.0f, 1.0f);
  block.shape[3] = flare ? std::max(settings.flareHalo, 0.0f) : 0.0f;
  block.more[0] = across / down;
  if (!lensPass(cb, Flare, {steps[std::min<size_t>(2, steps.size() - 1)].get()},
                *flares, block))
    return false;
  if (settings.streaks <= 0.0f)
    return true;

  // A ray's light falls off by as much each pixel, and so in three steps of
  // eight as well as in one of 512. To a hundredth where it ends.
  const float length = std::max(settings.streakLength, 0.01f) * down;
  const float left = std::exp(std::log(0.01f) / length);
  const int lines = std::clamp(settings.streakCount, 1, 4);
  for (int ray = 0; ray < lines * 2; ++ray) {
    const double angle = settings.streakAngle * std::numbers::pi / 180.0 +
                         std::numbers::pi * ray / lines;
    PhGpuTexture *from = &bright;
    float stride = 1.0f;
    for (int step = 0; step < 3; ++step, stride *= 8.0f) {
      const bool last = step == 2;
      LensLightBlock along{};
      // Towards the light, which is the other way; up is less of v.
      along.shape[0] = static_cast<float>(-std::cos(angle)) * stride / across;
      along.shape[1] = static_cast<float>(std::sin(angle)) * stride / down;
      along.shape[2] = std::pow(left, stride);
      // As much light in all, whatever the length.
      along.shape[3] = last ? (1.0f - left) * settings.streaks : 1.0f;
      PhGpuTexture &to = last ? *flares : *rays[step];
      if (!lensPass(cb, last ? RayEnd : Ray, {from}, to, along, last))
        return false;
      from = &to;
    }
  }
  return true;
}

bool PhBloom::Impl::addUp(PhGpuCommandBuffer &cb,
                          const PhBloomSettings &settings) {
  PhGpuTexture *dirt = settings.dirt && settings.dirtStrength > 0.0f &&
                               settings.dirt->isGpuReady()
                           ? settings.dirt->gpuTexture()
                           : nullptr;
  LensLightBlock block{};
  block.shape[0] = settings.tint.r * settings.intensity;
  block.shape[1] = settings.tint.g * settings.intensity;
  block.shape[2] = settings.tint.b * settings.intensity;
  block.more[0] = dirt ? settings.dirtStrength : 0.0f;
  block.more[1] = dirt && phHoldsLinearLight(dirt->format()) ? 1.0f : 0.0f;
  return lensPass(cb, Whole,
                  {steps[0].get(), flares.get(), dirt ? dirt : flares.get()},
                  *whole, block);
}

PhBloom::PhBloom() : _impl(std::make_unique<Impl>()) {}
PhBloom::~PhBloom() = default;

PhGpuSampler *PhBloom::sampler() const { return _impl->sampler.get(); }

PhColor PhBloom::strength(const PhBloomSettings &settings) {
  if (settings.usesLens())
    return {1.0f, 1.0f, 1.0f, 1.0f};
  return {settings.tint.r * settings.intensity,
          settings.tint.g * settings.intensity,
          settings.tint.b * settings.intensity, 1.0f};
}

bool PhBloom::isSeen(const PhBloomSettings &settings) {
  return settings.intensity > 0.0f || settings.flare > 0.0f ||
         settings.streaks > 0.0f;
}

PhGpuTexture *PhBloom::render(PhGpuCommandBuffer &cb, const Source &source,
                              const PhBloomSettings &settings) {
  return _impl->render(cb, source, settings, nullptr);
}

PhPictureMix::Box PhBloom::nearOf(const Box &area, Size all) {
  const Size half = halfOf(all), quarter = halfOf(half);
  const Size wide = halfOf(quarter);
  if (area.empty() || std::min(wide.width, wide.height) < 2 * kSmallest)
    return {};
  // What the larger steps have of their own, and what that comes to.
  const Box bright =
      PhPictureMix::spread(area, all, half, kDownReach, kDownReach);
  const Box down =
      PhPictureMix::spread(bright, half, quarter, kDownReach, kDownReach);
  const Box up = bright.with(
      PhPictureMix::spread(down, quarter, half, kUpReach, kUpReach));
  return area.with(PhPictureMix::spread(up, half, all, 0.0f, 0.0f));
}

// With `glow`, the light for its `fine` alone, and the rest as its `wide`.
PhGpuTexture *PhBloom::Impl::render(PhGpuCommandBuffer &cb,
                                    const Source &source,
                                    const PhBloomSettings &settings,
                                    Glow *glow) {
  if (!source.texture || !source.texture->isValid())
    return nullptr;
  PhGpuTexture &picture = *source.texture;
  const Size all = source.all.width ? source.all : sizeOf(picture);
  PhGpuPipeline *bright = stepPipeline(Bright);
  PhGpuPipeline *down = stepPipeline(Down);
  PhGpuPipeline *up = stepPipeline(Up);
  if (!bright || !down || !up || !ensure(all.width, all.height, source.wraps) ||
      (glow && steps.size() <= kWide))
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

  // Where there is anything in each.
  std::vector<Box> areas(steps.size());
  for (size_t i = 0; i < steps.size(); ++i) {
    PhGpuTexture &from = i == 0 ? picture : *steps[i - 1];
    if (!source.area || source.wraps)
      areas[i] = allOf(*steps[i]);
    else
      areas[i] = spread(i == 0 ? *source.area : areas[i - 1],
                        i == 0 ? all : sizeOf(from), *steps[i], kDownReach);
    if (!pass(cb, i == 0 ? *bright : *down, from, *steps[i],
              i == 0 ? first : blockFor(from), false, areas[i]))
      return nullptr;
  }
  const bool lens = !glow && settings.usesLens();
  if (!lens)
    dropLens();
  else if (!ensureLens() || !lensLight(cb, settings))
    return nullptr;
  for (size_t i = steps.size() - 1; i > 0; --i) {
    Box to = spread(areas[i], sizeOf(*steps[i]), *steps[i - 1], kUpReach);
    if (glow && i <= kWide) {
      Box needed = readFor(glow->fine, all, sizeOf(*steps[0]), 0.5f);
      if (i == 2)
        needed = readFor(needed, sizeOf(*steps[0]), sizeOf(*steps[1]),
                         kUpReach + 0.5f);
      to = to.cut(needed);
    }
    areas[i - 1] = areas[i - 1].with(to);
    if (!pass(cb, *up, *steps[i], *steps[i - 1], blockFor(*steps[i]), true,
              areas[i - 1]))
      return nullptr;
    if (glow && i - 1 == kWide &&
        !makeWide(cb, all, areas[kWide], settings, blockFor(*steps[kWide]),
                  *glow))
      return nullptr;
  }
  if (lens && !addUp(cb, settings))
    return nullptr;
  // A lens's goes all over.
  if (source.area)
    *source.area = lens ? allOf(*steps[0]) : areas[0];
  return lens ? whole.get() : steps[0].get();
}

// The step an eighth of the size, once those below are in it, as what the ones
// above would make of it: each takes only a part of what it gets.
bool PhBloom::Impl::makeWide(PhGpuCommandBuffer &cb, Size all, const Box &area,
                             const PhBloomSettings &settings, BloomBlock block,
                             Glow &glow) {
  PhGpuPipeline *pipeline = stepPipeline(Wide);
  PhGpuTexture &from = *steps[kWide];
  glow.wide = PhTexturePool::take(from.width(), from.height(), kLightFormat);
  if (!pipeline || !glow.wide)
    return false;
  const float share =
      settings.intensity * std::pow(block.params[2], static_cast<float>(kWide));
  block.part[0] = settings.tint.r * share;
  block.part[1] = settings.tint.g * share;
  block.part[2] = settings.tint.b * share;
  block.part[3] = glow.isSignal ? 1.0f : 0.0f;
  block.texel[3] = 0.0f;
  const Box lit = spread(area, sizeOf(from), *glow.wide, kUpReach);
  // PhPictureMix looks two of its pixels around.
  glow.area =
      glow.fine.with(PhPictureMix::spread(lit, sizeOf(from), all, 2.0f, 2.0f));
  return pass(cb, *pipeline, from, *glow.wide, block, false, lit);
}

bool PhBloom::apply(PhGpuCommandBuffer &cb, PhGpuTexture &picture,
                    PhGpuTexture &target, const PhBloomSettings &settings,
                    Box *area, PhPictureMix::Corner at) {
  Box lit = area ? *area : allOf(target);
  PhGpuTexture *light = render(
      cb, {.texture = &picture, .area = &lit, .all = sizeOf(target), .at = at},
      settings);
  if (!light)
    return false;
  const Box seen = (area ? *area : allOf(target))
                       .with(spread(lit, sizeOf(*light), target, 0.0f));
  if (area)
    *area = seen;
  return _impl->apply(cb, {&picture, at}, {&target, {}}, sizeOf(target), *light,
                      settings, seen);
}

bool PhBloom::applyNear(PhGpuCommandBuffer &cb, const Part &picture,
                        const Part &target, Size all,
                        const PhBloomSettings &settings, Glow &glow) {
  glow.isSignal = !phHoldsLinearLight(target.texture->format());
  Box lit = glow.area;
  PhGpuTexture *light = _impl->render(
      cb,
      {.texture = picture.texture, .area = &lit, .all = all, .at = picture.at},
      settings, &glow);
  return light && glow.wide &&
         _impl->apply(cb, picture, target, all, *light, settings, glow.fine);
}

// Into what of `target` is `seen`, a box of all there is to draw.
bool PhBloom::Impl::apply(PhGpuCommandBuffer &cb, const Part &picture,
                          const Part &on, Size all, PhGpuTexture &light,
                          const PhBloomSettings &settings, const Box &seen) {
  PhGpuTexture &target = *on.texture;
  PhGpuPipeline *pipeline = applyPipeline(target.format());
  if (!pipeline)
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
  if (!seen.empty())
    cb.setScissor(
        {seen.x0 - on.at.x, seen.y0 - on.at.y, seen.width(), seen.height()});
  ApplyBlock block{};
  const PhColor much = strength(settings);
  block.light[0] = much.r;
  block.light[1] = much.g;
  block.light[2] = much.b;
  constexpr float kTerms[] = {1.0f, 0.0f, 2.0f};
  block.light[3] = kTerms[phTargetTerms(target.format())];
  block.at[0] = on.at.x - picture.at.x;
  block.at[1] = on.at.y - picture.at.y;
  const auto width = static_cast<float>(all.width),
             height = static_cast<float>(all.height);
  block.part[0] = static_cast<float>(target.width()) / width;
  block.part[1] = static_cast<float>(target.height()) / height;
  block.part[2] = static_cast<float>(on.at.x) / width;
  block.part[3] = static_cast<float>(on.at.y) / height;
  cb.bindGraphicsPipeline(*pipeline);
  cb.bindFragmentSampler(0, *picture.texture, *sampler);
  cb.bindFragmentSampler(1, light, *sampler);
  cb.pushFragmentUniformData(0, bytesOf(block));
  cb.draw(3);
  cb.endRenderPass();
  // For the next picture that glows.
  steps.clear();
  dropLens();
  return true;
}
