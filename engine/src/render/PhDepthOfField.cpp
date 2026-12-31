#include "render/PhDepthOfField.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <memory>

namespace {

constexpr PhGpuTextureFormat kColor = PhPostProcessChain::HdrFormat;
constexpr PhGpuTextureFormat kSpread = PhGpuTextureFormat::RG16F;
// A tile looks this many of its neighbours far (depth_of_field.frag.hlsl).
constexpr int kReach = 2;
constexpr int kSmallestTile = 4;

// Must match depth_of_field.frag.hlsl's DepthOfFieldBlock.
struct Block {
  float lens[4] = {};
  int32_t sizes[4] = {};
  int32_t tiles[4] = {};
  float texel[4] = {};
};

enum Pass { Split, Tiles, Reach, Gather, Smooth, Mix };

PhScreenPasses &passes() {
  static PhScreenPasses all("PhDepthOfField",
                            {{"dof_split", 2, {kColor, kSpread}},
                             {"dof_tiles", 1, {kSpread}},
                             {"dof_reach", 1, {kSpread}},
                             {"dof_gather", 3, {kColor, kSpread}},
                             {"dof_smooth", 3, {kColor, kSpread}},
                             {"dof_mix", 4, {kColor}}});
  return all;
}

} // namespace

struct PhDepthOfField::Impl {
  std::unique_ptr<PhGpuTexture> sharp; // the picture as it came
  // At half its size, drawn from one into the other and back.
  std::unique_ptr<PhGpuTexture> colors[2];
  std::unique_ptr<PhGpuTexture> spreads[2];
  std::unique_ptr<PhGpuTexture> tiles[2];
};

PhDepthOfField::PhDepthOfField() : _impl(std::make_unique<Impl>()) {}
PhDepthOfField::~PhDepthOfField() = default;

bool PhDepthOfField::render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
                            PhGpuTexture &metres, const PhFocus &focus) {
  // Less than this is not to be seen.
  if (focus.maxRadius < 0.5f || focus.farRadius <= 0.0f)
    return true;
  const int width = static_cast<int>(picture.width());
  const int height = static_cast<int>(picture.height());
  const int halfWidth = (width + 1) / 2, halfHeight = (height + 1) / 2;
  // Large enough that the furthest spread stays within reach.
  const int tile = std::max(
      kSmallestTile,
      static_cast<int>(std::ceil((focus.maxRadius * 0.5f + 0.5f) / kReach)));
  const int across = (halfWidth + tile - 1) / tile;
  const int down = (halfHeight + tile - 1) / tile;

  Impl &own = *_impl;
  if (width <= 0 || height <= 0 || !passes().prepare() ||
      !PhScreenPasses::ensure(own.sharp, kColor, width, height))
    return false;
  for (int i = 0; i < 2; ++i)
    if (!PhScreenPasses::ensure(own.colors[i], kColor, halfWidth, halfHeight) ||
        !PhScreenPasses::ensure(own.spreads[i], kSpread, halfWidth,
                                halfHeight) ||
        !PhScreenPasses::ensure(own.tiles[i], kSpread, across, down))
      return false;

  Block block;
  block.lens[0] = focus.metres;
  block.lens[1] = focus.farRadius;
  block.lens[2] = focus.maxRadius;
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = halfWidth;
  block.sizes[3] = halfHeight;
  block.tiles[0] = tile;
  block.tiles[1] = across;
  block.tiles[2] = down;
  block.texel[0] = 1.0f / static_cast<float>(own.colors[0]->width());
  block.texel[1] = 1.0f / static_cast<float>(own.colors[0]->height());
  // The longer way is the radius.
  const float aspect = std::clamp(focus.aspect, 0.25f, 4.0f);
  block.texel[2] = std::min(aspect, 1.0f);
  block.texel[3] = std::min(1.0f / aspect, 1.0f);
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));

  const auto draw = [&](Pass pass, std::initializer_list<PhGpuTexture *> from,
                        std::initializer_list<PhGpuTexture *> into, int w,
                        int h) {
    return passes().draw(commands, pass, from, into, w, h, bytes);
  };

  if (!draw(Split, {&picture, &metres},
            {own.colors[0].get(), own.spreads[0].get()}, halfWidth,
            halfHeight) ||
      !draw(Tiles, {own.spreads[0].get()}, {own.tiles[0].get()}, across,
            down) ||
      !draw(Reach, {own.tiles[0].get()}, {own.tiles[1].get()}, across, down) ||
      !draw(Gather,
            {own.colors[0].get(), own.spreads[0].get(), own.tiles[1].get()},
            {own.colors[1].get(), own.spreads[1].get()}, halfWidth,
            halfHeight) ||
      !draw(Smooth,
            {own.colors[1].get(), own.spreads[1].get(), own.tiles[1].get()},
            {own.colors[0].get(), own.spreads[0].get()}, halfWidth, halfHeight))
    return false;
  commands.blitTexture(picture, *own.sharp, 0, 0, width, height, PhColor(), 0,
                       0, width, height, false);
  return draw(
      Mix,
      {own.colors[0].get(), own.spreads[0].get(), &metres, own.sharp.get()},
      {&picture}, width, height);
}
