#include "render/PhBouncedLight.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <cmath>
#include <cstdint>
#include <utility>

namespace {

constexpr PhGpuTextureFormat kColor = PhPostProcessChain::HdrFormat;
constexpr PhGpuTextureFormat kMetres = PhGpuTextureFormat::R32F;
constexpr PhGpuTextureFormat kInfo = PhGpuTextureFormat::RG16F;
// One that was not drawn for so long, in seconds, starts anew.
constexpr double kForgotten = 1.0;

// Must match bounced_light.frag.hlsl's BounceBlock.
struct Block {
  float start[3][4] = {};
  float along[3][4] = {};
  float before[3][4] = {};
  float limits[4] = {};
  float scales[4] = {};
  int32_t sizes[4] = {};
};

enum Pass { Half, Trace, Blend, Smooth, Whole };

PhScreenPasses &passes() {
  static PhScreenPasses all("PhBouncedLight",
                            {{"bounce_half", 2, {kColor, kMetres}},
                             {"bounce_trace", 3, {kColor}},
                             {"bounce_blend", 5, {kColor, kInfo}},
                             {"bounce_smooth", 4, {kColor}},
                             {"bounce_whole", 3, {kColor}}});
  return all;
}

} // namespace

struct PhBouncedLight::Kept {
  struct Step {
    std::unique_ptr<PhGpuTexture> light;
    std::unique_ptr<PhGpuTexture> info;
    double time = 0.0;
    uint32_t count = 0;
    int width = 0;
    int height = 0;
    bool isThere = false;
  };
  Step now;
  Step previous;
};

struct PhBouncedLight::Impl {
  std::unique_ptr<PhGpuTexture> seen; // of every other point
  std::unique_ptr<PhGpuTexture> metres;
  std::unique_ptr<PhGpuTexture> found;
  std::unique_ptr<PhGpuTexture> smooth;
  std::unique_ptr<PhGpuTexture> whole;
  std::unique_ptr<PhGpuTexture> nothing; // where none is kept
};

PhBouncedLight::PhBouncedLight() : _impl(std::make_unique<Impl>()) {}
PhBouncedLight::~PhBouncedLight() = default;

PhGpuTexture *PhBouncedLight::render(PhGpuCommandBuffer &commands,
                                     const View &view,
                                     const PhBouncedLightSettings &settings) {
  const auto lines = phViewLines(view.viewProjection, view.eye);
  if (!lines || !passes().prepare())
    return nullptr;
  const int across = (view.width + 1) / 2, down = (view.height + 1) / 2;

  std::erase_if(_kept, [&](const auto &entry) {
    return entry.first != view.name &&
           std::abs(view.time - entry.second.now.time) > kForgotten;
  });
  Kept &kept = _kept[view.name];
  if (kept.now.isThere && view.time < kept.now.time)
    kept.now.isThere = kept.previous.isThere = false;
  if (kept.now.isThere && view.time > kept.now.time)
    std::swap(kept.now, kept.previous);
  kept.now.isThere = false;
  const Kept::Step &last = kept.previous;
  const bool isLaidOver = last.isThere && last.time == view.timeBefore &&
                          last.width == view.width &&
                          last.height == view.height;

  Impl &own = *_impl;
  if (!PhScreenPasses::ensure(own.seen, kColor, across, down) ||
      !PhScreenPasses::ensure(own.metres, kMetres, across, down) ||
      !PhScreenPasses::ensure(own.found, kColor, across, down) ||
      !PhScreenPasses::ensure(own.smooth, kColor, across, down) ||
      !PhScreenPasses::ensure(own.whole, kColor, view.width, view.height) ||
      !PhScreenPasses::ensure(own.nothing, kColor, 1, 1) ||
      !PhScreenPasses::ensure(kept.now.light, kColor, across, down) ||
      !PhScreenPasses::ensure(kept.now.info, kInfo, across, down))
    return nullptr;

  Block block;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column) {
      block.start[row][column] = static_cast<float>(lines->start(row, column));
      block.along[row][column] = static_cast<float>(lines->along(row, column));
    }
  phPointsFromEye(block.before, view.before, view.eye);
  // What the height of the picture is in metres, one metre off or anywhere.
  const double tall =
      2.0 * (lines->perspective ? lines->along : lines->start).col(1).norm();
  block.limits[0] = settings.distance;
  block.limits[1] = settings.thickness;
  block.limits[2] = settings.intensity;
  block.limits[3] = lines->perspective ? 1.0f : 0.0f;
  kept.now.count = isLaidOver ? last.count + 1 : 0;
  block.scales[0] = static_cast<float>(view.height / tall);
  block.scales[1] = static_cast<float>(view.picture->mipLevels());
  block.scales[2] = static_cast<float>(kept.now.count % 64);
  block.scales[3] = isLaidOver ? 1.0f : 0.0f;
  block.sizes[0] = view.width;
  block.sizes[1] = view.height;
  block.sizes[2] = across;
  block.sizes[3] = down;
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));
  if (!passes().draw(commands, Half, {view.seen, view.metres},
                     {own.seen.get(), own.metres.get()}, across, down, bytes) ||
      !passes().draw(commands, Trace,
                     {own.seen.get(), own.metres.get(), view.picture},
                     {own.found.get()}, across, down, bytes) ||
      !passes().draw(commands, Blend,
                     {own.seen.get(), own.metres.get(), own.found.get(),
                      isLaidOver ? last.light.get() : own.nothing.get(),
                      isLaidOver ? last.info.get() : own.nothing.get()},
                     {kept.now.light.get(), kept.now.info.get()}, across, down,
                     bytes) ||
      !passes().draw(commands, Smooth,
                     {own.seen.get(), own.metres.get(), kept.now.light.get(),
                      kept.now.info.get()},
                     {own.smooth.get()}, across, down, bytes) ||
      !passes().draw(commands, Whole,
                     {view.seen, view.metres, own.smooth.get()},
                     {own.whole.get()}, view.width, view.height, bytes))
    return nullptr;
  kept.now.time = view.time;
  kept.now.width = view.width;
  kept.now.height = view.height;
  kept.now.isThere = true;
  return own.whole.get();
}
