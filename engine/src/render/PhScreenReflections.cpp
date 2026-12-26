#include "render/PhScreenReflections.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPostProcessChain.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace {

constexpr PhGpuTextureFormat kColor = PhPostProcessChain::HdrFormat;
constexpr PhGpuTextureFormat kWide = PhGpuTextureFormat::RG16F;
constexpr PhGpuTextureFormat kMetres = PhGpuTextureFormat::R32F;
// One that was not drawn for so long, in seconds, is not mirrored any more.
constexpr double kForgotten = 1.0;
// Smaller than these there is nothing left to tell apart.
constexpr uint32_t kLevels = 7;

// Must match reflections.frag.hlsl's ReflectionBlock.
struct Block {
  float start[3][4] = {};
  float along[3][4] = {};
  float view[3][4] = {};
  float before[3][4] = {};
  float ahead[4] = {};
  float limits[4] = {};
  int32_t sizes[4] = {};
};

enum Pass { Trace, Smooth, Keep };

PhScreenPasses &passes() {
  static PhScreenPasses all("PhScreenReflections",
                            {{"ssr_trace", 3, {kColor, kWide}},
                             {"ssr_smooth", 4, {kColor}},
                             {"ssr_keep", 2, {kColor}}});
  return all;
}

// A point from the eye to x, y and w of a view.
void setRows(float (&rows)[3][4], const PhMatrix4f &viewProjection,
             const PhVector3f &eye) {
  constexpr int kRows[] = {0, 1, 3};
  for (int row = 0; row < 3; ++row) {
    double sum = viewProjection(kRows[row], 3);
    for (int column = 0; column < 3; ++column) {
      rows[row][column] = viewProjection(kRows[row], column);
      sum += static_cast<double>(rows[row][column]) * eye[column];
    }
    rows[row][3] = static_cast<float>(sum);
  }
}

bool ensurePicture(std::unique_ptr<PhGpuTexture> &texture, uint32_t width,
                   uint32_t height) {
  if (texture && texture->width() == width && texture->height() == height)
    return true;
  texture.reset();
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device())
    return false;
  auto made = server->device()->newTexture();
  made->setFormat(kColor);
  made->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  made->setSize(width, height);
  made->setMipLevels(std::min(
      kLevels, static_cast<uint32_t>(std::bit_width(std::max(width, height)))));
  if (!made->create())
    return false;
  texture = std::move(made);
  return true;
}

} // namespace

struct PhScreenReflections::Kept {
  struct Picture {
    std::unique_ptr<PhGpuTexture> color;
    PhMatrix4f viewProjection = PhMatrix4f::Identity();
    double time = 0.0;
    bool isThere = false;
  };
  Picture now;
  Picture previous;
};

struct PhScreenReflections::Impl {
  std::unique_ptr<PhGpuTexture> seen;
  std::unique_ptr<PhGpuTexture> depth;
  std::unique_ptr<PhGpuTexture> metres;
  std::unique_ptr<PhGpuTexture> found;
  std::unique_ptr<PhGpuTexture> wide;
  std::unique_ptr<PhGpuTexture> smooth;
  std::unique_ptr<PhGpuTexture> both; // with the occlusion
  PhOcclusionRenderData data;
};

PhScreenReflections::PhScreenReflections() : _impl(std::make_unique<Impl>()) {}
PhScreenReflections::~PhScreenReflections() = default;

const PhOcclusionRenderData *PhScreenReflections::render(
    PhGpuCommandBuffer &commands, const std::string &view, double time,
    uint32_t step, const PhScreenReflectionsSettings &settings,
    const PhMatrix4f &viewProjection, const PhVector3f &eye, int width,
    int height, const PhViewMotion &motion,
    const PhOcclusionRenderData *occlusion,
    const std::function<void()> &drawSeen) {
  const auto found = _kept.find(view);
  if (found == _kept.end() || !motion.isKnown || width <= 0 || height <= 0)
    return nullptr;
  Kept &kept = found->second;
  // For another output the picture of this moment is there already.
  const Kept::Picture &before =
      kept.now.isThere && kept.now.time < time ? kept.now : kept.previous;
  if (!before.isThere || before.time != motion.previousTime)
    return nullptr;
  Impl &own = *_impl;
  const auto lines = phViewLines(viewProjection, eye);
  if (!lines || !passes().prepare() ||
      !PhScreenPasses::ensure(own.seen, kColor, width, height) ||
      !PhScreenPasses::ensure(own.depth, PhGpuTextureFormat::D32F, width,
                              height) ||
      !PhScreenPasses::ensure(own.metres, kMetres, width, height) ||
      !PhScreenPasses::ensure(own.found, kColor, width, height) ||
      !PhScreenPasses::ensure(own.wide, kWide, width, height) ||
      !PhScreenPasses::ensure(own.smooth, kColor, width, height))
    return nullptr;

  PhGpuColorTargetInfo color;
  color.texture = own.seen.get();
  color.clear = true;
  color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
  PhGpuDepthStencilTargetInfo depth;
  depth.texture = own.depth.get();
  depth.clearDepthEnabled = true;
  depth.storeDepth = true;
  if (!commands.beginRenderPass(&color, 1, &depth))
    return nullptr;
  PhGpuViewport viewport;
  viewport.w = static_cast<float>(width);
  viewport.h = static_cast<float>(height);
  const PhGpuScissor area{0, 0, width, height};
  commands.setViewport(viewport);
  commands.setScissor(area);
  drawSeen();
  commands.endRenderPass();
  if (!phDrawDepthMetres(commands, *own.depth, *own.metres, viewProjection, eye,
                         &area))
    return nullptr;

  Block block;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column) {
      block.start[row][column] = static_cast<float>(lines->start(row, column));
      block.along[row][column] = static_cast<float>(lines->along(row, column));
    }
  setRows(block.view, viewProjection, eye);
  setRows(block.before, before.viewProjection, eye);
  for (int axis = 0; axis < 3; ++axis)
    block.ahead[axis] = static_cast<float>(lines->ahead[axis]);
  // What the height of the picture is in metres, one metre off or anywhere.
  const double tall =
      2.0 * (lines->perspective ? lines->along : lines->start).col(1).norm();
  block.ahead[3] = static_cast<float>(height / tall);
  block.limits[0] = settings.distance;
  block.limits[1] = settings.thickness;
  block.limits[2] = settings.maxRoughness;
  block.limits[3] = lines->perspective ? 1.0f : 0.0f;
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = static_cast<int32_t>(before.color->mipLevels());
  block.sizes[3] = static_cast<int32_t>(step);
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));
  if (!passes().draw(commands, Trace,
                     {own.seen.get(), own.metres.get(), before.color.get()},
                     {own.found.get(), own.wide.get()}, width, height, bytes) ||
      !passes().draw(
          commands, Smooth,
          {own.seen.get(), own.metres.get(), own.found.get(), own.wide.get()},
          {own.smooth.get()}, width, height, bytes))
    return nullptr;

  PhOcclusionRenderData &data = own.data;
  if (occlusion && occlusion->texture) {
    const int across = (width + 1) / 2, down = (height + 1) / 2;
    if (!PhScreenPasses::ensure(own.both, kColor, width, height + down))
      return nullptr;
    commands.blitTexture(*own.smooth, *own.both, 0, 0, width, height, PhColor(),
                         0, 0, width, height, false);
    commands.blitTexture(*occlusion->texture, *own.both, 0, height, across,
                         down, PhColor(), 0, 0, across, down, false);
    data = *occlusion;
    data.texture = own.both.get();
    data.firstRow = height;
  } else {
    data = {};
    data.texture = own.smooth.get();
    data.occludes = false;
  }
  data.sampler = PhSceneDepth::sampler();
  data.viewProjection = viewProjection;
  data.ahead = PhVector3f(Eigen::Vector3f(lines->ahead.cast<float>()));
  data.eye = eye;
  data.width = width;
  data.height = height;
  data.mirrors = true;
  return &data;
}

bool PhScreenReflections::keep(PhGpuCommandBuffer &commands,
                               const std::string &view, double time,
                               const PhMatrix4f &viewProjection,
                               PhGpuTexture &picture, PhGpuTexture &metres) {
  std::erase_if(_kept, [&](const auto &entry) {
    return entry.first != view &&
           std::abs(time - entry.second.now.time) > kForgotten;
  });
  Kept &kept = _kept[view];
  if (kept.now.isThere && time < kept.now.time)
    kept.now.isThere = kept.previous.isThere = false;
  if (kept.now.isThere && time > kept.now.time)
    std::swap(kept.now, kept.previous);
  kept.now.isThere = false;
  const uint32_t width = picture.width(), height = picture.height();
  if (!ensurePicture(kept.now.color, width, height))
    return false;
  if (!passes().prepare() ||
      !passes().draw(commands, Keep, {&picture, &metres},
                     {kept.now.color.get()}, static_cast<int>(width),
                     static_cast<int>(height), PhByteArray(size_t{16})))
    return false;
  if (kept.now.color->mipLevels() > 1)
    commands.generateMipmaps(*kept.now.color);
  kept.now.viewProjection = viewProjection;
  kept.now.time = time;
  kept.now.isThere = true;
  return true;
}
