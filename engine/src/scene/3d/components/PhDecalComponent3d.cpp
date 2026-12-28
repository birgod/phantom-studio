#include "scene/3d/components/PhDecalComponent3d.hpp"

#include "asset/PhAssetMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPrimitiveBatch.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhShapeOutline3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace {

const PhColor kGizmoColor{1.0f, 1.0f, 1.0f, 1.0f};
const PhColor kGizmoSelectedColor{1.0f, 0.6f, 0.1f, 1.0f};
constexpr float kGizmoRadiusPx = 12.0f;

PhVector3f columnOf(const PhMatrix4f &world, int column) {
  return {world(0, column), world(1, column), world(2, column)};
}

PhGpuTexture *readyOf(const PhRef<PhTextureResource> &texture) {
  auto *made = texture.get();
  return made && made->isGpuReady() ? made->gpuTexture() : nullptr;
}

} // namespace

struct PhDecalComponent3d::Impl {
  PhVector3f size{1.0f, 1.0f, 0.5f};
  PhColor baseColor{1.0f, 1.0f, 1.0f, 1.0f};
  float opacity = 1.0f;
  float colorWeight = 1.0f;
  float baseMetalness = 0.0f;
  float specularRoughness = 0.5f;
  float surfaceWeight = 1.0f;
  float normalScale = 1.0f;
  PhColor emissionColor{1.0f, 1.0f, 1.0f, 1.0f};
  float emissionLuminance = 0.0f;
  float depthFade = 0.0f;
  float angleLimit = 80.0f;
  int sortingOrder = 0;
  PhRef<PhTextureResource> baseColorMap;
  PhRef<PhTextureResource> metalnessRoughnessMap;
  PhRef<PhTextureResource> normalMap;
};

PhDecalComponent3d::PhDecalComponent3d() : _impl(std::make_unique<Impl>()) {}
PhDecalComponent3d::~PhDecalComponent3d() = default;

PhVector3f PhDecalComponent3d::size() const { return _impl->size; }
void PhDecalComponent3d::setSize(const PhVector3f &value) {
  const PhVector3f most(std::max(value.x(), 0.0f), std::max(value.y(), 0.0f),
                        std::max(value.z(), 0.0f));
  if (_impl->size == most)
    return;
  _impl->size = most;
  notifyPropertyChanged("size");
}

PhColor PhDecalComponent3d::baseColor() const { return _impl->baseColor; }
void PhDecalComponent3d::setBaseColor(const PhColor &value) {
  if (_impl->baseColor == value)
    return;
  _impl->baseColor = value;
  notifyPropertyChanged("baseColor");
}

PhRef<PhTextureResource> PhDecalComponent3d::baseColorMap() const {
  return _impl->baseColorMap.shared();
}
void PhDecalComponent3d::setBaseColorMap(PhRef<PhTextureResource> texture) {
  if (_impl->baseColorMap.shared() == texture.shared())
    return;
  _impl->baseColorMap = texture.shared();
  notifyPropertyChanged("baseColorMap");
}

float PhDecalComponent3d::opacity() const { return _impl->opacity; }
void PhDecalComponent3d::setOpacity(float value) {
  value = std::clamp(value, 0.0f, 1.0f);
  if (_impl->opacity == value)
    return;
  _impl->opacity = value;
  notifyPropertyChanged("opacity");
}

float PhDecalComponent3d::colorWeight() const { return _impl->colorWeight; }
void PhDecalComponent3d::setColorWeight(float value) {
  value = std::clamp(value, 0.0f, 1.0f);
  if (_impl->colorWeight == value)
    return;
  _impl->colorWeight = value;
  notifyPropertyChanged("colorWeight");
}

float PhDecalComponent3d::baseMetalness() const { return _impl->baseMetalness; }
void PhDecalComponent3d::setBaseMetalness(float value) {
  value = std::clamp(value, 0.0f, 1.0f);
  if (_impl->baseMetalness == value)
    return;
  _impl->baseMetalness = value;
  notifyPropertyChanged("baseMetalness");
}

float PhDecalComponent3d::specularRoughness() const {
  return _impl->specularRoughness;
}
void PhDecalComponent3d::setSpecularRoughness(float value) {
  value = std::clamp(value, 0.0f, 1.0f);
  if (_impl->specularRoughness == value)
    return;
  _impl->specularRoughness = value;
  notifyPropertyChanged("specularRoughness");
}

PhRef<PhTextureResource> PhDecalComponent3d::metalnessRoughnessMap() const {
  return _impl->metalnessRoughnessMap.shared();
}
void PhDecalComponent3d::setMetalnessRoughnessMap(
    PhRef<PhTextureResource> texture) {
  if (_impl->metalnessRoughnessMap.shared() == texture.shared())
    return;
  _impl->metalnessRoughnessMap = texture.shared();
  notifyPropertyChanged("metalnessRoughnessMap");
}

float PhDecalComponent3d::surfaceWeight() const { return _impl->surfaceWeight; }
void PhDecalComponent3d::setSurfaceWeight(float value) {
  value = std::clamp(value, 0.0f, 1.0f);
  if (_impl->surfaceWeight == value)
    return;
  _impl->surfaceWeight = value;
  notifyPropertyChanged("surfaceWeight");
}

PhRef<PhTextureResource> PhDecalComponent3d::normalMap() const {
  return _impl->normalMap.shared();
}
void PhDecalComponent3d::setNormalMap(PhRef<PhTextureResource> texture) {
  if (_impl->normalMap.shared() == texture.shared())
    return;
  _impl->normalMap = texture.shared();
  notifyPropertyChanged("normalMap");
}

float PhDecalComponent3d::normalScale() const { return _impl->normalScale; }
void PhDecalComponent3d::setNormalScale(float value) {
  value = std::max(value, 0.0f);
  if (_impl->normalScale == value)
    return;
  _impl->normalScale = value;
  notifyPropertyChanged("normalScale");
}

PhColor PhDecalComponent3d::emissionColor() const {
  return _impl->emissionColor;
}
void PhDecalComponent3d::setEmissionColor(const PhColor &value) {
  if (_impl->emissionColor == value)
    return;
  _impl->emissionColor = value;
  notifyPropertyChanged("emissionColor");
}

float PhDecalComponent3d::emissionLuminance() const {
  return _impl->emissionLuminance;
}
void PhDecalComponent3d::setEmissionLuminance(float value) {
  value = std::max(value, 0.0f);
  if (_impl->emissionLuminance == value)
    return;
  _impl->emissionLuminance = value;
  notifyPropertyChanged("emissionLuminance");
}

float PhDecalComponent3d::depthFade() const { return _impl->depthFade; }
void PhDecalComponent3d::setDepthFade(float value) {
  value = std::clamp(value, 0.0f, 1.0f);
  if (_impl->depthFade == value)
    return;
  _impl->depthFade = value;
  notifyPropertyChanged("depthFade");
}

float PhDecalComponent3d::angleLimit() const { return _impl->angleLimit; }
void PhDecalComponent3d::setAngleLimit(float value) {
  value = std::clamp(value, 0.0f, 180.0f);
  if (_impl->angleLimit == value)
    return;
  _impl->angleLimit = value;
  notifyPropertyChanged("angleLimit");
}

int PhDecalComponent3d::sortingOrder() const { return _impl->sortingOrder; }
void PhDecalComponent3d::setSortingOrder(int value) {
  if (_impl->sortingOrder == value)
    return;
  _impl->sortingOrder = value;
  notifyPropertyChanged("sortingOrder");
}

bool PhDecalComponent3d::getLightData(PhLightRenderData &out) const {
  if (!node() || _impl->opacity <= 0.0f)
    return false;
  // One whose picture is still being read would be a plain box.
  if (_impl->baseColorMap && !readyOf(_impl->baseColorMap))
    return false;
  const PhMatrix4f world = node()->worldMatrix();
  Eigen::Matrix4f box = world.toEigen();
  float corner = 0.0f;
  for (int axis = 0; axis < 3; ++axis) {
    box.col(axis) *= _impl->size[axis];
    corner += box.col(axis).norm();
  }
  if (!(std::abs(box.topLeftCorner<3, 3>().determinant()) > 1e-12f))
    return false;
  out.kind = PhLightKind::Decal;
  out.position = columnOf(world, 3);
  out.direction = columnOf(world, 2).normalized();
  // No corner of it is further than that, however a parent has leant it over.
  out.range = corner * 0.5f;
  out.frustum = PhMatrix4f(Eigen::Matrix4f(box.inverse()));
  out.color = _impl->baseColor;
  out.intensity = _impl->opacity;

  PhDecalRenderData &decal = out.decal;
  decal.normalScale = _impl->normalScale;
  decal.roughness = _impl->specularRoughness;
  decal.metalness = _impl->baseMetalness;
  decal.colorWeight = _impl->colorWeight;
  decal.surfaceWeight = _impl->surfaceWeight;
  decal.emission = PhColor(_impl->emissionColor.r * _impl->emissionLuminance,
                           _impl->emissionColor.g * _impl->emissionLuminance,
                           _impl->emissionColor.b * _impl->emissionLuminance);
  decal.fade = _impl->depthFade;
  decal.cosLimit =
      std::cos(_impl->angleLimit * std::numbers::pi_v<float> / 180.0f);
  return true;
}

PhGpuTexture *PhDecalComponent3d::cookieTexture() const {
  return readyOf(_impl->baseColorMap);
}

std::array<PhGpuTexture *, 2> PhDecalComponent3d::detailTextures() const {
  return {readyOf(_impl->normalMap), readyOf(_impl->metalnessRoughnessMap)};
}

void PhDecalComponent3d::renderGizmo(const PhEditorDrawContext &context) {
  if (!node())
    return;
  const PhMatrix4f world = node()->worldMatrix();
  const PhVector3f origin = columnOf(world, 3);
  const PhColor &color = context.selected ? kGizmoSelectedColor : kGizmoColor;

  // A sheet with a corner turned over.
  const float pixel = context.worldPerPixel(origin);
  const auto at = [&](float x, float y) {
    return PhVector3f(origin + context.cameraRight * (x * pixel) +
                      context.cameraUp * (y * pixel));
  };
  const PhVector3f sheet[] = {at(-9.0f, -9.0f), at(-9.0f, 9.0f), at(9.0f, 9.0f),
                              at(9.0f, -2.0f), at(2.0f, -9.0f)};
  context.batch.addPolyline(sheet, 5, 2.0f, color, true);
  context.batch.addLine(at(2.0f, -9.0f), at(2.0f, -2.0f), 2.0f, color);
  context.batch.addLine(at(2.0f, -2.0f), at(9.0f, -2.0f), 2.0f, color);
  if (!context.selected)
    return;
  const PhShapeOutline3d outline{context.batch, world, color};
  outline.box(_impl->size);
  // Which way it is put on.
  outline.line({0.0f, 0.0f, _impl->size.z() * -0.5f},
               {0.0f, 0.0f, _impl->size.z() * 0.5f});
}

float PhDecalComponent3d::pick(const PhPickContext &context) const {
  return node() ? context.hitMarker(columnOf(node()->worldMatrix(), 3),
                                    kGizmoRadiusPx)
                : -1.0f;
}

bool PhDecalComponent3d::pickRect(const PhRectPickContext &context) const {
  return node() && context.containsPoint(columnOf(node()->worldMatrix(), 3));
}

void PhDecalComponent3d::onUpdate(double /*deltaTime*/) {
  // A video goes on, a file that changed is read again.
  for (auto *texture :
       {&_impl->baseColorMap, &_impl->metalnessRoughnessMap, &_impl->normalMap})
    if (*texture)
      (*texture)->update();
}

PH_REGISTRATION {
  PhType<PhDecalComponent3d>("DecalComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhLightSource3d>()
      .typeMeta(PhMeta::NodePreset, "Decal")
      .typeMeta(PhMeta::PresetCategory, "Rendering")
      .property("size", &PhDecalComponent3d::size, &PhDecalComponent3d::setSize)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How large its box is: what of a surface is in it shows the decal")
      .property("baseColor", &PhDecalComponent3d::baseColor,
                &PhDecalComponent3d::setBaseColor)
      .property("baseColorMap", &PhDecalComponent3d::baseColorMap,
                &PhDecalComponent3d::setBaseColorMap)
      .meta(PhMeta::Description,
            "Its picture, whose transparency is where the decal is")
      .property("opacity", &PhDecalComponent3d::opacity,
                &PhDecalComponent3d::setOpacity)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("colorWeight", &PhDecalComponent3d::colorWeight,
                &PhDecalComponent3d::setColorWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description, "How much of its colour it gives; at 0 only "
                                 "the gloss, the metal and the bumps change")
      .property("baseMetalness", &PhDecalComponent3d::baseMetalness,
                &PhDecalComponent3d::setBaseMetalness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("specularRoughness", &PhDecalComponent3d::specularRoughness,
                &PhDecalComponent3d::setSpecularRoughness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("metalnessRoughnessMap",
                &PhDecalComponent3d::metalnessRoughnessMap,
                &PhDecalComponent3d::setMetalnessRoughnessMap)
      .meta(PhMeta::PictureUse, "Any")
      .meta(PhMeta::Description, "Green is roughness, blue is metalness")
      .property("surfaceWeight", &PhDecalComponent3d::surfaceWeight,
                &PhDecalComponent3d::setSurfaceWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of its roughness and metalness it gives")
      .property("normalMap", &PhDecalComponent3d::normalMap,
                &PhDecalComponent3d::setNormalMap)
      .meta(PhMeta::PictureUse, "Any")
      .property("normalScale", &PhDecalComponent3d::normalScale,
                &PhDecalComponent3d::setNormalScale)
      .meta(PhMeta::Min, 0.0)
      .property("emissionColor", &PhDecalComponent3d::emissionColor,
                &PhDecalComponent3d::setEmissionColor)
      .property("emissionLuminance", &PhDecalComponent3d::emissionLuminance,
                &PhDecalComponent3d::setEmissionLuminance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How much the picture shines")
      .property("depthFade", &PhDecalComponent3d::depthFade,
                &PhDecalComponent3d::setDepthFade)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(
          PhMeta::Description,
          "Over how much of the way to the front and back of its box it fades")
      .property("angleLimit", &PhDecalComponent3d::angleLimit,
                &PhDecalComponent3d::setAngleLimit)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 180.0)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description, "How far a surface may be turned away from it")
      .property("sortingOrder", &PhDecalComponent3d::sortingOrder,
                &PhDecalComponent3d::setSortingOrder)
      .meta(PhMeta::Description, "A higher one lies on a lower one");
}
