#include "render/PhViewPasses.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <cstdint>

namespace {
constexpr auto kDistances = PhGpuTextureFormat::RGBA32F;
constexpr auto kNormals = PhGpuTextureFormat::RGBA16F;

PhScreenPasses &passes() {
  static PhScreenPasses all("PhViewPasses",
                            {{"view_passes", 3, {kDistances, kNormals}}});
  return all;
}

// Must match view_passes.frag.hlsl's.
struct Block {
  float lineStart[3][4] = {};
  float lineAlong[3][4] = {};
  float pathStart[3][4] = {};
  float pathAlong[3][4] = {};
  int32_t sizes[4] = {};
};
} // namespace

PhViewPasses::PhViewPasses() = default;
PhViewPasses::~PhViewPasses() = default;

bool PhViewPasses::render(PhGpuCommandBuffer &commands,
                          const PhMatrix4f &viewProjection,
                          const PhVector3f &eye, int width, int height,
                          const PhViewMotion &motion, double seconds,
                          PhGpuTexture *moved,
                          const std::function<void()> &drawSeen) {
  _seconds = 0.0;
  const auto lines = phViewLines(viewProjection, eye);
  if (!lines || width <= 0 || height <= 0 || !passes().prepare())
    return false;
  const auto across = static_cast<uint32_t>(width);
  const auto down = static_cast<uint32_t>(height);
  // What materials are drawn into.
  if (!PhScreenPasses::ensure(_seen, PhPostProcessChain::HdrFormat, across,
                              down) ||
      !PhScreenPasses::ensure(_depth, PhGpuTextureFormat::D32F, across, down) ||
      !PhScreenPasses::ensure(_metres, PhGpuTextureFormat::R32F, across,
                              down) ||
      !PhScreenPasses::ensure(_distances, kDistances, across, down) ||
      !PhScreenPasses::ensure(_normals, kNormals, across, down))
    return false;

  PhGpuColorTargetInfo color;
  color.texture = _seen.get();
  color.clear = true;
  color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  PhGpuDepthStencilTargetInfo depth;
  depth.texture = _depth.get();
  depth.clearDepthEnabled = true;
  depth.storeDepth = true;
  if (!commands.beginRenderPass(&color, 1, &depth))
    return false;
  PhGpuViewport viewport;
  viewport.w = static_cast<float>(width);
  viewport.h = static_cast<float>(height);
  const PhGpuScissor area{0, 0, width, height};
  commands.setViewport(viewport);
  commands.setScissor(area);
  drawSeen();
  commands.endRenderPass();
  if (!phDrawDepthMetres(commands, *_depth, *_metres, viewProjection, eye,
                         &area))
    return false;

  Block block;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column) {
      block.lineStart[row][column] =
          static_cast<float>(lines->start(row, column));
      block.lineAlong[row][column] =
          static_cast<float>(lines->along(row, column));
    }
  const bool isKnown = motion.isKnown && seconds > 0.0 &&
                       phMotionPath(motion, block.pathStart, block.pathAlong);
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = isKnown ? 1 : 0;
  block.sizes[3] = moved ? 1 : 0;
  if (!passes().draw(commands, 0,
                     {_seen.get(), _metres.get(), moved ? moved : _seen.get()},
                     {_distances.get(), _normals.get()}, width, height,
                     PhByteArray(reinterpret_cast<const uint8_t *>(&block),
                                 sizeof(block))))
    return false;
  _seconds = isKnown ? seconds : 0.0;
  return true;
}
