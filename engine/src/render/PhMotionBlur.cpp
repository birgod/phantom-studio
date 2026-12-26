#include "render/PhMotionBlur.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

#include <Eigen/Dense>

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

// Where a point of the picture was before is
//   start * (x, y, 1) + metres * along * (x, y, 1)
// in clip space (PhViewLines).
bool pathOf(const PhViewMotion &motion, Block &block) {
  const auto lines = phViewLines(motion.viewProjection, motion.eye);
  if (!lines)
    return false;
  const Eigen::Matrix4d before = motion.previous.toEigen().cast<double>();
  Eigen::Matrix3d start = lines->start; // of the point, in the world
  start.col(2) += motion.eye.toEigen().cast<double>();

  Eigen::Matrix<double, 3, 4> clip; // rows x, y, w
  clip << before.row(0), before.row(1), before.row(3);
  Eigen::Matrix3d from = clip.leftCols<3>() * start;
  from.col(2) += clip.col(3);
  const Eigen::Matrix3d to = clip.leftCols<3>() * lines->along;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column) {
      block.start[row][column] = static_cast<float>(from(row, column));
      block.along[row][column] = static_cast<float>(to(row, column));
    }
  return true;
}

} // namespace

struct PhMotionBlur::Impl {
  std::unique_ptr<PhGpuTexture> sharp; // the picture as it came
  std::unique_ptr<PhGpuTexture> speed;
  std::unique_ptr<PhGpuTexture> tiles[2];
  std::unique_ptr<PhGpuTexture> moved; // how far the things that moved did
  std::unique_ptr<PhGpuTexture> movedDepth;
};

PhMotionBlur::PhMotionBlur() : _impl(std::make_unique<Impl>()) {}
PhMotionBlur::~PhMotionBlur() = default;

bool PhMotionBlur::render(PhGpuCommandBuffer &commands, PhGpuTexture &picture,
                          PhGpuTexture &metres, const PhViewMotion &motion,
                          const std::function<void()> &drawMoved) {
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
  if (!pathOf(motion, block))
    return false;
  Impl &own = *_impl;
  if (width <= 0 || height <= 0 || !passes().prepare() ||
      !PhScreenPasses::ensure(own.sharp, kColor, width, height) ||
      !PhScreenPasses::ensure(own.speed, kSpeed, width, height) ||
      !PhScreenPasses::ensure(own.tiles[0], kSpeed, across, down) ||
      !PhScreenPasses::ensure(own.tiles[1], kSpeed, across, down))
    return false;

  if (drawMoved) {
    if (!PhScreenPasses::ensure(own.moved, PhMotionFormat, width, height) ||
        !PhScreenPasses::ensure(own.movedDepth, PhGpuTextureFormat::D32F, width,
                                height))
      return false;
    PhGpuColorTargetInfo color;
    color.texture = own.moved.get();
    color.clear = true;
    color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
    PhGpuDepthStencilTargetInfo depth;
    depth.texture = own.movedDepth.get();
    depth.clearDepthEnabled = true;
    depth.storeDepth = false;
    if (!commands.beginRenderPass(&color, 1, &depth))
      return false;
    PhGpuViewport viewport;
    viewport.w = static_cast<float>(width);
    viewport.h = static_cast<float>(height);
    commands.setViewport(viewport);
    commands.setScissor(PhGpuScissor{0, 0, width, height});
    drawMoved();
    commands.endRenderPass();
  }

  // To either side of where it is now, so half of the way each.
  block.amount[0] = motion.share * 0.5f;
  block.amount[1] = motion.maxRadius;
  block.amount[2] = motion.multisampled ? 1.0f : 0.0f;
  block.amount[3] = drawMoved ? 1.0f : 0.0f;
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = tile;
  block.texel[0] = 1.0f / static_cast<float>(own.sharp->width());
  block.texel[1] = 1.0f / static_cast<float>(own.sharp->height());
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));

  if (!passes().draw(commands, Speed,
                     {&metres, drawMoved ? own.moved.get() : &metres},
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
