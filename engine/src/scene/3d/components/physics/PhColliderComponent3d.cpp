#include "scene/3d/components/physics/PhColliderComponent3d.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhObjectMeta.hpp"
#include "physics/PhCollisionShapeSize.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhCollisionShapeResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPhysicsMaterialResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <utility>

struct PhColliderComponent3d::Impl {
  PhRef<PhCollisionShapeResource> shape;
  PhDrawnCollision drawnMesh = PhDrawnCollision::Off;
  std::shared_ptr<PhCollisionShapeResource> drawn;
  PhRef<PhPhysicsMaterialResource> material;
  PhTransformf localTransform;
  bool trigger = false;
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
  float contactMargin = 0.0f;
  PhRef<PhPhysicsSettingsResource> settings;
  PhVector3f surfaceLinearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f surfaceAngularVelocity{0.0f, 0.0f, 0.0f};

  // Of the shape as large as it is here.
  mutable PhCollisionShapeSize sized;
  mutable std::shared_ptr<PhCollisionShapeResource::SizedField> sizedField;
  mutable std::shared_ptr<const PhDistanceField> field;
};

PhColliderComponent3d::PhColliderComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhColliderComponent3d::~PhColliderComponent3d() = default;

PhRef<PhCollisionShapeResource> PhColliderComponent3d::shape() const {
  return _impl->shape.shared();
}

void PhColliderComponent3d::setShape(PhRef<PhCollisionShapeResource> shape) {
  if (_impl->shape.get() == shape.get())
    return;
  _impl->shape = shape.shared();
  _impl->sized = {};
  _impl->sizedField.reset();
  _impl->field.reset();
  notifyPropertyChanged("shape");
}

PhDrawnCollision PhColliderComponent3d::drawnMesh() const {
  return _impl->drawnMesh;
}

void PhColliderComponent3d::setDrawnMesh(PhDrawnCollision way) {
  if (_impl->drawnMesh == way)
    return;
  _impl->drawnMesh = way;
  _impl->sized = {};
  _impl->sizedField.reset();
  _impl->field.reset();
  if (way == PhDrawnCollision::Off)
    _impl->drawn.reset();
  notifyPropertyChanged("drawnMesh");
}

PhRef<PhCollisionShapeResource> PhColliderComponent3d::met() const {
  if (_impl->drawnMesh == PhDrawnCollision::Off)
    return shape();
  const bool isFirst = !_impl->drawn;
  if (isFirst)
    _impl->drawn = std::make_shared<PhCollisionShapeResource>();
  std::shared_ptr<const PhMesh3d> mesh;
  if (const PhNode3d *owner = node()) {
    // The first time it has to be there: what stands on it would fall.
    if (isFirst) {
      mesh = PhMeshModifierComponent3d::finishedMesh(*owner);
    } else if (const auto *component =
                   owner->getEnabledComponent<PhMeshComponent3d>()) {
      const PhMesh3dResource *drawn = component->drawnMesh();
      mesh = drawn ? drawn->mesh() : nullptr;
    }
    if (mesh && !mesh->isValid())
      mesh.reset();
  }
  _impl->drawn->collideWith(std::move(mesh),
                            _impl->drawnMesh == PhDrawnCollision::Hull);
  return PhRef<PhCollisionShapeResource>(_impl->drawn);
}

PhRef<PhPhysicsMaterialResource> PhColliderComponent3d::material() const {
  return _impl->material.shared();
}

void PhColliderComponent3d::setMaterial(
    PhRef<PhPhysicsMaterialResource> material) {
  if (_impl->material.get() == material.get())
    return;
  _impl->material = material.shared();
  notifyPropertyChanged("material");
}

PhTransformf PhColliderComponent3d::localTransform() const {
  return _impl->localTransform;
}

void PhColliderComponent3d::setLocalTransform(const PhTransformf &transform) {
  _impl->localTransform = transform;
  notifyPropertyChanged("localTransform");
}

PhTransformf PhColliderComponent3d::place() const {
  PhMatrix4f world = _impl->localTransform.toMatrix();
  PhQuaternionf turned = _impl->localTransform.rotation();
  if (const PhNode3d *on = node()) {
    world = on->worldMatrix() * world;
    for (; on; on = on->parent())
      turned = on->transform().rotation() * turned;
  }
  return phPhysicsPlace(world, turned);
}

std::shared_ptr<const PhDistanceField>
PhColliderComponent3d::distanceField(const PhVector3f &size) const {
  const auto shape = met();
  if (!shape.get())
    return nullptr;
  // The last there was, until that of another size is worked out.
  if (auto field = shape->distanceField(size, _impl->sizedField);
      field || !_impl->sizedField || !shape->collisionMesh())
    _impl->field = std::move(field);
  return _impl->field;
}

std::shared_ptr<const PhHeightField>
PhColliderComponent3d::heightField(const PhVector3f &size) const {
  const auto shape = met();
  return shape.get() ? _impl->sized.ground(shape->heightField(), size)
                     : nullptr;
}

bool PhColliderComponent3d::isTrigger() const { return _impl->trigger; }

void PhColliderComponent3d::setTrigger(bool trigger) {
  if (_impl->trigger == trigger)
    return;
  _impl->trigger = trigger;
  notifyPropertyChanged("trigger");
}

uint32_t PhColliderComponent3d::layer() const { return _impl->layer; }

void PhColliderComponent3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer)
    return;
  _impl->layer = layer;
  notifyPropertyChanged("layer");
}

uint32_t PhColliderComponent3d::mask() const { return _impl->mask; }

void PhColliderComponent3d::setMask(uint32_t mask) {
  if (_impl->mask == mask)
    return;
  _impl->mask = mask;
  notifyPropertyChanged("mask");
}

float PhColliderComponent3d::contactMargin() const {
  return _impl->contactMargin;
}

void PhColliderComponent3d::setContactMargin(float margin) {
  margin = std::max(0.0f, margin);
  if (_impl->contactMargin == margin)
    return;
  _impl->contactMargin = margin;
  notifyPropertyChanged("contactMargin");
}

PhRef<PhPhysicsSettingsResource> PhColliderComponent3d::settings() const {
  return _impl->settings;
}

void PhColliderComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

PhVector3f PhColliderComponent3d::surfaceLinearVelocity() const {
  return _impl->surfaceLinearVelocity;
}

void PhColliderComponent3d::setSurfaceLinearVelocity(
    const PhVector3f &velocity) {
  if (_impl->surfaceLinearVelocity == velocity)
    return;
  _impl->surfaceLinearVelocity = velocity;
  notifyPropertyChanged("surfaceLinearVelocity");
}

PhVector3f PhColliderComponent3d::surfaceAngularVelocity() const {
  return _impl->surfaceAngularVelocity;
}

void PhColliderComponent3d::setSurfaceAngularVelocity(
    const PhVector3f &velocity) {
  if (_impl->surfaceAngularVelocity == velocity)
    return;
  _impl->surfaceAngularVelocity = velocity;
  notifyPropertyChanged("surfaceAngularVelocity");
}

PH_REGISTRATION {
  PhEnum<PhDrawnCollision>("DrawnCollision")
      .module("Scene3d")
      .value("Off", PhDrawnCollision::Off)
      .value("Surface", PhDrawnCollision::Surface)
      .value("Hull", PhDrawnCollision::Hull);

  PhType<PhColliderComponent3d>("ColliderComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Collider")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .property("shape", &PhColliderComponent3d::shape,
                &PhColliderComponent3d::setShape)
      .meta(PhMeta::Owned)
      .property("drawnMesh", &PhColliderComponent3d::drawnMesh,
                &PhColliderComponent3d::setDrawnMesh)
      .meta(PhMeta::Description,
            "Collides with the mesh its node shows in place of the Shape, as a "
            "Geometry Graph or a Displace left it. Surface is for ground and "
            "walls, which do not fall; Hull is for what does, and fills its "
            "hollows.")
      .property("material", &PhColliderComponent3d::material,
                &PhColliderComponent3d::setMaterial)
      .meta(PhMeta::Owned)
      .property("contactMargin", &PhColliderComponent3d::contactMargin,
                &PhColliderComponent3d::setContactMargin)
      .property("settings", &PhColliderComponent3d::settings,
                &PhColliderComponent3d::setSettings)
      .meta(PhMeta::NoLease)
      .property("surfaceLinearVelocity",
                &PhColliderComponent3d::surfaceLinearVelocity,
                &PhColliderComponent3d::setSurfaceLinearVelocity)
      .property("surfaceAngularVelocity",
                &PhColliderComponent3d::surfaceAngularVelocity,
                &PhColliderComponent3d::setSurfaceAngularVelocity)
      .property("localTransform", &PhColliderComponent3d::localTransform,
                &PhColliderComponent3d::setLocalTransform)
      .property("trigger", &PhColliderComponent3d::isTrigger,
                &PhColliderComponent3d::setTrigger)
      .property("layer", &PhColliderComponent3d::layer,
                &PhColliderComponent3d::setLayer)
      .property("mask", &PhColliderComponent3d::mask,
                &PhColliderComponent3d::setMask);
}
