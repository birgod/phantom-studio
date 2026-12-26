#include "render/PhMotionBlur.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace {

constexpr PhGpuTextureFormat kColor = PhPostProcessChain::HdrFormat;
constexpr PhGpuTextureFormat kSpeed = PhGpuTextureFormat::RGBA16F;
constexpr int kSmallestTile = 8;

// Must match motion_blur.frag.hlsl's MotionBlurBlock.
struct Block {
  float start[3][4] = {};
  float along[3][4] = {};
  float amount[4] = {};
  int32_t sizes[4] = {};
  float texel[4] = {};
};

enum Pass { Speed, Tiles, Reach, Gather };

PhScreenPasses &passes() {
  static PhScreenPasses all("PhMotionBlur", {{"motion_speed", 2, {kSpeed}},
                                             {"motion_tiles", 1, {kSpeed}},
                                             {"motion_reach", 1, {kSpeed}},
                                             {"motion_gather", 3, {kColor}}});
  return all;
}

} // namespace

struct PhMotionBlur::Impl {
  std::unique_ptr<PhGpuTexture> sharp; // the picture as it came
  std::unique_ptr<PhGpuTexture> speed;
  std::unique_ptr<PhGpuTexture> tiles[2];
};

PhMotionBlur::PhMotionBlur() : _impl(std::make_unique<Impl>()) {}
PhMotionBlur::~PhMotionBlur() = default;

bool PhMotionBlur::render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
                          PhGpuTexture &metres, const PhViewMotion &motion,
                          PhGpuTexture *moved) {
  // Less than this is not to be seen.
  if (motion.maxRadius < 0.5f || motion.share <= 0.0f)
    return true;
  const int width = static_cast<int>(picture.width());
  const int height = static_cast<int>(picture.height());
  // A tile and the ones beside it hold all that can reach a point of it.
  const int tile =
      std::max(kSmallestTile, static_cast<int>(std::ceil(motion.maxRadius)));
  const int across = (width + tile - 1) / tile;
  const int down = (height + tile - 1) / tile;

  Block block;
  if (!phMotionPath(motion, block.start, block.along))
    return false;
  Impl &own = *_impl;
  if (width <= 0 || height <= 0 || !passes().prepare() ||
      !PhScreenPasses::ensure(own.sharp, kColor, width, height) ||
      !PhScreenPasses::ensure(own.speed, kSpeed, width, height) ||
      !PhScreenPasses::ensure(own.tiles[0], kSpeed, across, down) ||
      !PhScreenPasses::ensure(own.tiles[1], kSpeed, across, down))
    return false;

  // To either side of where it is now, so half of the way each.
  block.amount[0] = motion.share * 0.5f;
  block.amount[1] = motion.maxRadius;
  block.amount[2] = motion.multisampled ? 1.0f : 0.0f;
  block.amount[3] = moved ? 1.0f : 0.0f;
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = tile;
  block.texel[0] = 1.0f / static_cast<float>(own.sharp->width());
  block.texel[1] = 1.0f / static_cast<float>(own.sharp->height());
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));

  if (!passes().draw(commands, Speed, {&metres, moved ? moved : &metres},
                     {own.speed.get()}, width, height, bytes) ||
      !passes().draw(commands, Tiles, {own.speed.get()}, {own.tiles[0].get()},
                     across, down, bytes) ||
      !passes().draw(commands, Reach, {own.tiles[0].get()},
                     {own.tiles[1].get()}, across, down, bytes))
    return false;
  commands.blitTexture(picture, *own.sharp, 0, 0, width, height, PhColor(), 0,
                       0, width, height, false);
  return passes().draw(commands, Gather,
                       {own.sharp.get(), own.speed.get(), own.tiles[1].get()},
                       {&picture}, width, height, bytes);
}
