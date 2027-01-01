#include "scene/3d/PhDrawnVolume3d.hpp"

#include "math/PhAABB.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhVolumeMaterialResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <utility>

namespace {

const PhColor kGizmoColor{1.0f, 0.6f, 0.1f, 1.0f};

// By their bits: x, y, z.
std::array<PhVector3f, 8> cornersOf(const PhMatrix4f &world,
                                    const PhVector3f &size) {
  std::array<PhVector3f, 8> corners;
  for (int i = 0; i < 8; ++i) {
    const auto at =
        world * PhVector4f(size.x() * ((i & 1) ? 0.5f : -0.5f),
                           size.y() * ((i & 2) ? 0.5f : -0.5f),
                           size.z() * ((i & 4) ? 0.5f : -0.5f), 1.0f);
    corners[i] = PhVector3f(at(0), at(1), at(2));
  }
  return corners;
}

} // namespace

PhDrawnVolume3d::PhDrawnVolume3d() = default;
PhDrawnVolume3d::~PhDrawnVolume3d() = default;

PhRef<PhVolumeMaterialResource> PhDrawnVolume3d::material() const {
  return _material;
}
void PhDrawnVolume3d::setMaterial(PhRef<PhVolumeMaterialResource> material) {
  if (_material.shared() == material.shared())
    return;
  _material = std::move(material);
  notifyPropertyChanged("material");
}
void PhDrawnVolume3d::setEdgeSoftness(float metres) {
  set(_edgeSoftness, std::max(metres, 0.0f), "edgeSoftness");
}
void PhDrawnVolume3d::setOpacity(float opacity) {
  set(_opacity, std::max(opacity, 0.0f), "opacity");
}
void PhDrawnVolume3d::setTint(const PhColor &tint) { set(_tint, tint, "tint"); }
void PhDrawnVolume3d::setSteps(int steps) {
  set(_steps, std::clamp(steps, 8, 512), "steps");
}
void PhDrawnVolume3d::setCastShadows(bool castShadows) {
  set(_castShadows, castShadows, "castShadows");
}

PhVolumeLook PhDrawnVolume3d::look() const {
  PhVolumeLook look;
  if (_material)
    look = *_material->look();
  look.opacity *= _opacity;
  for (float PhColor::*part : {&PhColor::r, &PhColor::g, &PhColor::b})
    look.tint.*part *= _tint.*part;
  return look;
}

bool PhDrawnVolume3d::drawsInPass(PhRender3dPass pass) const {
  return pass == PhRender3dPass::Transparent;
}

bool PhDrawnVolume3d::readsSceneDepth() const {
  return shownSmoke() != nullptr;
}

PhVolumeDraw PhDrawnVolume3d::drawIn(const PhRender3dContext &context) const {
  PhVolumeDraw draw = drawnBox();
  draw.viewProjection = context.viewProjection;
  draw.cameraPosition = context.cameraPosition;
  draw.sampleCount = context.sampleCount;
  draw.sceneDepth = context.sceneDepth;
  draw.fog = context.fog;
  draw.lighting = context.lighting;
  return draw;
}

std::optional<PhSmokeCaster> PhDrawnVolume3d::shadowCaster() const {
  PhGpuTexture *const smoke = shownSmoke();
  if (!_castShadows || !smoke || !node())
    return std::nullopt;
  return PhSmokeCaster{drawnBox(), smoke, node()->shownLayers()};
}

void PhDrawnVolume3d::prepareView3d(const PhRender3dContext &context) {
  if (PhGpuTexture *const smoke = shownSmoke(); smoke && node())
    _light.prepare(context.commandBuffer, *smoke, drawIn(context));
}

void PhDrawnVolume3d::render3d(const PhRender3dContext &context) {
  if (PhGpuTexture *const smoke = shownSmoke(); smoke && node())
    phDrawVolume(context.commandBuffer, *smoke, _light.texture(),
                 drawIn(context));
}

void PhDrawnVolume3d::renderDepth3d(const PhDepthRender3dContext &context) {
  PhGpuTexture *const smoke = shownSmoke();
  if (!context.mark || !smoke || !node())
    return;
  PhVolumeDraw draw = drawnBox();
  draw.viewProjection = context.viewProjection;
  draw.cameraPosition = context.cameraPosition;
  draw.mark = context.mark;
  phDrawVolume(context.commandBuffer, *smoke, nullptr, draw);
}

void PhDrawnVolume3d::renderGizmo(const PhEditorDrawContext &context) {
  if (context.selected && node() && boxSize() != PhVector3f::Zero())
    PhShapeOutline3d{context.batch, boxMatrix(), kGizmoColor}.box(boxSize());
}

// Its box: where the smoke is, the GPU alone knows.
float PhDrawnVolume3d::pick(const PhPickContext &context) const {
  const PhVector3f size = boxSize();
  if (hasFlag(PhComponentFlag::EditorOnly) || !node() ||
      size == PhVector3f::Zero())
    return -1.0f;
  const PhMatrix4f toBox = boxMatrix().inverse();
  if (!toBox.toEigen().allFinite())
    return -1.0f;
  PhAABB box;
  box.expand(PhVector3f(size * -0.5f));
  box.expand(PhVector3f(size * 0.5f));
  const PhVector3f &from = context.rayOrigin;
  const PhVector3f &along = context.rayDirection;
  const auto o = toBox * PhVector4f(from.x(), from.y(), from.z(), 1.0f);
  const auto d = toBox * PhVector4f(along.x(), along.y(), along.z(), 0.0f);
  float t = 0.0f;
  return box.intersectRay(PhVector3f(o(0), o(1), o(2)),
                          PhVector3f(d(0), d(1), d(2)), t)
             ? t
             : -1.0f;
}

bool PhDrawnVolume3d::pickRect(const PhRectPickContext &context) const {
  if (hasFlag(PhComponentFlag::EditorOnly) || !node() ||
      boxSize() == PhVector3f::Zero())
    return false;
  const auto corners = cornersOf(boxMatrix(), boxSize());
  static constexpr int kSides[6][4] = {{0, 1, 3, 2}, {4, 5, 7, 6},
                                       {0, 1, 5, 4}, {2, 3, 7, 6},
                                       {0, 2, 6, 4}, {1, 3, 7, 5}};
  return std::ranges::any_of(kSides, [&](const int (&side)[4]) {
    const PhVector3f polygon[4] = {corners[side[0]], corners[side[1]],
                                   corners[side[2]], corners[side[3]]};
    return context.overlaps(std::span<const PhVector3f>(polygon));
  });
}

// No constructor: what it is, not something to make.
PH_REGISTRATION {
  PhType<PhDrawnVolume3d>("DrawnVolume3d")
      .module("Scene3d")
      .base<PhComponent3d>();
}
