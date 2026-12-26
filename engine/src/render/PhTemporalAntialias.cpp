#include "render/PhTemporalAntialias.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

constexpr PhGpuTextureFormat kColor = PhPostProcessChain::HdrFormat;
// One that was not drawn for so long, in seconds, is not looked at any more.
constexpr double kForgotten = 1.0;
constexpr uint32_t kOffsets = 8;

// Must match temporal.frag.hlsl's TemporalBlock.
struct Block {
  float start[3][4] = {};
  float along[3][4] = {};
  float amount[4] = {};
  int32_t sizes[4] = {};
  float aside[4] = {};
};

PhScreenPasses &passes() {
  static PhScreenPasses all("PhTemporalAntialias",
                            {{"temporal", 6, {kColor, kColor, kColor}}});
  return all;
}

// Halton's: any few in a row are spread evenly.
float spread(uint32_t i, uint32_t base) {
  float share = 1.0f, at = 0.0f;
  for (; i > 0; i /= base) {
    share /= static_cast<float>(base);
    at += share * static_cast<float>(i % base);
  }
  return at;
}

} // namespace

struct PhTemporalAntialias::Kept {
  struct Picture {
    std::unique_ptr<PhGpuTexture> color;
    // temporal.frag.hlsl's.
    std::unique_ptr<PhGpuTexture> noted;
    std::unique_ptr<PhGpuTexture> thin;
  };
  Picture now;
  Picture previous;
  double time = 0.0;
  double previousTime = 0.0;
  PhVector2f offset{0.0f, 0.0f};
  PhVector2f previousOffset{0.0f, 0.0f};
  bool hasNow = false;
  bool hasPrevious = false;
};

PhTemporalAntialias::PhTemporalAntialias() = default;
PhTemporalAntialias::~PhTemporalAntialias() = default;

PhVector2f PhTemporalAntialias::offset(uint32_t step) {
  if (step == 0)
    return PhVector2f(0.0f, 0.0f);
  const uint32_t i = (step - 1) % kOffsets + 1;
  return PhVector2f(spread(i, 2) - 0.5f, spread(i, 3) - 0.5f);
}

bool PhTemporalAntialias::render(PhGpuCommandBuffer &commands,
                                 const std::string &view, double time,
                                 const PhTemporalAntialiasSettings &settings,
                                 PhGpuTexture &picture, PhGpuTexture &metres,
                                 PhGpuTexture *moved,
                                 const PhViewMotion &motion,
                                 const PhVector2f &offset) {
  std::erase_if(_kept, [&](const auto &entry) {
    return entry.first != view &&
           std::abs(time - entry.second.time) > kForgotten;
  });
  const int width = static_cast<int>(picture.width());
  const int height = static_cast<int>(picture.height());
  Kept &own = _kept[view];
  if (own.hasNow && time < own.time)
    own.hasNow = own.hasPrevious = false;
  if (own.hasNow && time > own.time) {
    std::swap(own.now, own.previous);
    own.previousTime = own.time;
    own.previousOffset = own.offset;
    own.hasPrevious = true;
  }
  own.time = time;
  own.offset = offset;
  own.hasNow = false;
  if (width <= 0 || height <= 0 || !passes().prepare() ||
      !PhScreenPasses::ensure(own.now.color, kColor, width, height) ||
      !PhScreenPasses::ensure(own.now.noted, kColor, width, height) ||
      !PhScreenPasses::ensure(own.now.thin, kColor, width, height))
    return false;

  // The first of them is as it came, but the next is laid over it.
  Block block;
  const bool isLaid = own.hasPrevious && motion.isKnown &&
                      own.previousTime == motion.previousTime &&
                      phMotionPath(motion, block.start, block.along);
  block.amount[0] = std::clamp(settings.steadiness, 0.0f, 0.98f);
  block.amount[1] = moved ? 1.0f : 0.0f;
  block.amount[2] = isLaid ? 1.0f : 0.0f;
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.aside[0] = own.previousOffset.x() - offset.x();
  block.aside[1] = offset.y() - own.previousOffset.y(); // pixels count down
  const auto before = [&](const std::unique_ptr<PhGpuTexture> &texture) {
    return isLaid ? texture.get() : &picture;
  };
  if (!passes().draw(
          commands, 0,
          {&picture, &metres, moved ? moved : &metres,
           before(own.previous.color), before(own.previous.noted),
           before(own.previous.thin)},
          {own.now.color.get(), own.now.noted.get(), own.now.thin.get()}, width,
          height,
          PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                      sizeof(block))))
    return false;
  own.hasNow = true;
  if (isLaid)
    commands.blitTexture(*own.now.color, picture, 0, 0, width, height,
                         PhColor(), 0, 0, width, height, false);
  return true;
}
