#include "render/PhAmbientOcclusion.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhScreenPasses.hpp"
#include "render/PhViewLines.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>

namespace {

constexpr PhGpuTextureFormat kMetres = PhGpuTextureFormat::R32F;
constexpr PhGpuTextureFormat kOpen = PhGpuTextureFormat::RGBA16F;
// The furthest looked, as a share of the picture's height: beyond it the few
// samples there are would be too far apart to be of the same thing.
constexpr double kFurthest = 0.25;
// How far the shader looks for a radius: fading out from 0.9 of it to 1.2 comes
// nearest to what rays that stop at the radius find.
constexpr double kReach = 1.2;

// Must match ambient_occlusion.frag.hlsl's AmbientOcclusionBlock.
struct Block {
  float start[3][4] = {};
  float along[3][4] = {};
  float reach[4] = {};
  float furthest[4] = {};
  int32_t sizes[4] = {};
  float view[3][4] = {};
  float ahead[4] = {};
  float towards[4] = {};
};

enum Pass { Half, Trace, Smooth };

PhScreenPasses &passes() {
  static PhScreenPasses all("PhAmbientOcclusion", {{"ao_half", 1, {kMetres}},
                                                   {"ao_trace", 1, {kOpen}},
                                                   {"ao_smooth", 1, {kOpen}}});
  return all;
}

} // namespace

struct PhAmbientOcclusion::Impl {
  // The depth map's own: a pass writes a colour.
  std::unique_ptr<PhGpuTexture> unused;
  std::unique_ptr<PhGpuTexture> depth;
  std::unique_ptr<PhGpuTexture> metres;
  std::unique_ptr<PhGpuTexture> half;
  std::unique_ptr<PhGpuTexture> open[2];
  std::optional<PhOcclusionRenderData> data;
};

PhAmbientOcclusion::PhAmbientOcclusion() : _impl(std::make_unique<Impl>()) {}
PhAmbientOcclusion::~PhAmbientOcclusion() = default;

const PhOcclusionRenderData *PhAmbientOcclusion::data() const {
  return _impl->data ? &*_impl->data : nullptr;
}

bool PhAmbientOcclusion::render(
    PhGpuCommandBuffer &commands,
    const std::optional<PhAmbientOcclusionSettings> &asked,
    const std::optional<Contact> &contact, const PhMatrix4f &viewProjection,
    const PhVector3f &eye, int width, int height,
    const std::function<void()> &drawDepth) {
  Impl &own = *_impl;
  own.data.reset();
  const auto lines = phViewLines(viewProjection, eye);
  if (!lines || width <= 0 || height <= 0 || (!asked && !contact))
    return false;
  const int halfWidth = (width + 1) / 2;
  const int halfHeight = (height + 1) / 2;
  if (!passes().prepare() || !PhSceneDepth::sampler() ||
      !PhScreenPasses::ensure(own.unused, PhGpuTextureFormat::R8, width,
                              height) ||
      !PhScreenPasses::ensure(own.depth, PhGpuTextureFormat::D32F, width,
                              height) ||
      !PhScreenPasses::ensure(own.metres, kMetres, width, height) ||
      !PhScreenPasses::ensure(own.half, kMetres, halfWidth, halfHeight) ||
      !PhScreenPasses::ensure(own.open[0], kOpen, halfWidth, halfHeight) ||
      !PhScreenPasses::ensure(own.open[1], kOpen, halfWidth, halfHeight))
    return false;

  PhGpuColorTargetInfo color;
  color.texture = own.unused.get();
  color.clear = true;
  PhGpuDepthStencilTargetInfo depth;
  depth.texture = own.depth.get();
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
  drawDepth();
  commands.endRenderPass();
  if (!phDrawDepthMetres(commands, *own.depth, *own.metres, viewProjection, eye,
                         &area))
    return false;

  // Nothing further than nowhere is in the way of light from all round.
  const PhAmbientOcclusionSettings settings =
      asked.value_or(PhAmbientOcclusionSettings{0.0f, 1.0f, 0.0f});
  Block block;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 3; ++column) {
      block.start[row][column] = static_cast<float>(lines->start(row, column));
      block.along[row][column] = static_cast<float>(lines->along(row, column));
    }
  // What the height of the picture is in metres, one metre off or anywhere.
  const double tall =
      2.0 * (lines->perspective ? lines->along : lines->start).col(1).norm();
  const double reach = settings.radius * kReach;
  block.reach[0] = static_cast<float>(reach);
  block.reach[1] = static_cast<float>(reach / tall * halfHeight);
  block.reach[2] = lines->perspective ? 1.0f : 0.0f;
  block.reach[3] = settings.intensity;
  block.furthest[0] = static_cast<float>(kFurthest * halfHeight);
  block.sizes[0] = width;
  block.sizes[1] = height;
  block.sizes[2] = halfWidth;
  block.sizes[3] = halfHeight;
  phPointsFromEye(block.view, viewProjection, eye);
  for (int axis = 0; axis < 3; ++axis) {
    block.ahead[axis] = static_cast<float>(lines->ahead[axis]);
    block.towards[axis] = contact ? contact->towards(axis) : 0.0f;
  }
  block.towards[3] = contact ? contact->metres : 0.0f;
  const PhByteArray bytes(reinterpret_cast<const uint8_t *>(&block),
                          sizeof(block));
  if (!passes().draw(commands, Half, {own.metres.get()}, {own.half.get()},
                     halfWidth, halfHeight, bytes) ||
      !passes().draw(commands, Trace, {own.half.get()}, {own.open[0].get()},
                     halfWidth, halfHeight, bytes) ||
      !passes().draw(commands, Smooth, {own.open[0].get()}, {own.open[1].get()},
                     halfWidth, halfHeight, bytes))
    return false;

  PhOcclusionRenderData &data = own.data.emplace();
  data.texture = own.open[1].get();
  data.sampler = PhSceneDepth::sampler();
  data.viewProjection = viewProjection;
  data.ahead = PhVector3f(Eigen::Vector3f(lines->ahead.cast<float>()));
  data.eye = eye;
  data.width = width;
  data.height = height;
  data.radius = settings.radius;
  data.direct = settings.directLight;
  data.contactLight = contact ? contact->light : -1;
  return true;
}
