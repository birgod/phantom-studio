#include "render/PhViewPasses.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <unordered_map>

namespace {
constexpr auto kDistances = PhGpuTextureFormat::RGBA32F;
constexpr auto kNormals = PhGpuTextureFormat::RGBA16F;

PhScreenPasses &passes() {
  static PhScreenPasses all("PhViewPasses",
                            {{"view_passes", 3, {kDistances, kNormals}},
                             {"view_marks", 4, {PhGpuTextureFormat::RGBA8}}});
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

bool PhViewPasses::mark(PhGpuCommandBuffer &commands,
                        const PhMatrix4f &viewProjection, const PhVector3f &eye,
                        int width, int height,
                        const std::vector<std::string> &things,
                        const std::function<void(size_t, uint32_t)> &draw) {
  _names.clear();
  const auto across = static_cast<uint32_t>(std::max(width, 0));
  const auto down = static_cast<uint32_t>(std::max(height, 0));
  if (across == 0 || down == 0 || !_metres || !passes().prepare())
    return false;
  // Those that are too many are none.
  std::vector<uint16_t> numbers(things.size(), 0);
  std::unordered_map<std::string, uint16_t> known;
  for (size_t i = 0; i < things.size(); ++i) {
    const auto found = known.find(things[i]);
    if (found != known.end()) {
      numbers[i] = found->second;
    } else if (_names.size() < std::numeric_limits<uint16_t>::max()) {
      _names.push_back(things[i]);
      numbers[i] = static_cast<uint16_t>(_names.size());
      known.emplace(things[i], numbers[i]);
    }
  }

  const int count = _names.size() > 0xff ? 2 : 1;
  if (!PhScreenPasses::ensure(_markMetres, PhGpuTextureFormat::R32F, across,
                              down) ||
      !PhScreenPasses::ensure(_marks, PhGpuTextureFormat::RGBA8, across, down))
    return false;
  const PhGpuScissor area{0, 0, width, height};
  for (int byte = 0; byte < count; ++byte) {
    if (!PhScreenPasses::ensure(_bytes[byte], PhGpuTextureFormat::R8, across,
                                down))
      return false;
    PhGpuColorTargetInfo color;
    color.texture = _bytes[byte].get();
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
    commands.setViewport(viewport);
    commands.setScissor(area);
    for (size_t i = 0; i < things.size(); ++i) {
      const float value =
          static_cast<float>(numbers[i] >> (8 * byte) & 0xff) / 255.0f;
      commands.setBlendConstant(PhColor(value, value, value, value));
      draw(i, _picture);
    }
    commands.endRenderPass();
  }
  _picture = (_picture + 1) % (1u << 20); // a float holds it
  if (!phDrawDepthMetres(commands, *_depth, *_markMetres, viewProjection, eye,
                         &area))
    return false;
  const int32_t block[4] = {count, 0, 0, 0};
  return passes().draw(
      commands, 1,
      {_bytes[0].get(), _bytes[count - 1].get(), _markMetres.get(),
       _metres.get()},
      {_marks.get()}, width, height,
      PhByteArray(reinterpret_cast<const uint8_t *>(block), sizeof(block)));
}
