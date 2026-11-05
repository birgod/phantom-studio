#include "PhColliderComponent3d.hpp"
#include "PhCollisionShapeResource.hpp"
#include "PhPhysicsMaterialResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include <algorithm>

struct PhColliderComponent3d::Impl {
  PhResourceClaim<PhCollisionShapeResource> shape;
  PhResourceClaim<PhPhysicsMaterialResource> material;
  PhTransformf localTransform;
  bool active = false;
  bool trigger = false;
  uint32_t layer = 1;
  uint32_t mask = 0xffffffffu;
  float contactMargin = 0.0f;
  PhSharedRef<PhPhysicsSettingsResource> settings;
  PhVector3f surfaceLinearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f surfaceAngularVelocity{0.0f, 0.0f, 0.0f};
};

PhColliderComponent3d::PhColliderComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhColliderComponent3d::~PhColliderComponent3d() = default;

PhSharedRef<PhCollisionShapeResource> PhColliderComponent3d::getShape() const {
  return _impl->shape.shared();
}

void PhColliderComponent3d::setShape(
    PhSharedRef<PhCollisionShapeResource> shape) {
  if (_impl->shape.get() == shape.get())
    return;
  _impl->shape.set(shape.shared());
  _impl->shape.setActive(_impl->active);
  notifyPropertyChanged("shape");
}

PhSharedRef<PhPhysicsMaterialResource>
PhColliderComponent3d::getMaterial() const {
  return _impl->material.shared();
}

void PhColliderComponent3d::setMaterial(
    PhSharedRef<PhPhysicsMaterialResource> material) {
  if (_impl->material.get() == material.get())
    return;
  _impl->material.set(material.shared());
  _impl->material.setActive(_impl->active);
  notifyPropertyChanged("material");
}

PhTransformf PhColliderComponent3d::getLocalTransform() const {
  return _impl->localTransform;
}

void PhColliderComponent3d::setLocalTransform(const PhTransformf &transform) {
  _impl->localTransform = transform;
  notifyPropertyChanged("localTransform");
}

bool PhColliderComponent3d::isTrigger() const { return _impl->trigger; }

void PhColliderComponent3d::setTrigger(bool trigger) {
  if (_impl->trigger == trigger)
    return;
  _impl->trigger = trigger;
  notifyPropertyChanged("trigger");
}

uint32_t PhColliderComponent3d::getLayer() const { return _impl->layer; }

void PhColliderComponent3d::setLayer(uint32_t layer) {
  if (_impl->layer == layer)
    return;
  _impl->layer = layer;
  notifyPropertyChanged("layer");
}

uint32_t PhColliderComponent3d::getMask() const { return _impl->mask; }

void PhColliderComponent3d::setMask(uint32_t mask) {
  if (_impl->mask == mask)
    return;
  _impl->mask = mask;
  notifyPropertyChanged("mask");
}

void PhColliderComponent3d::onLoad() {
  _impl->active = true;
  _impl->shape.setActive(true);
  _impl->material.setActive(true);
}

void PhColliderComponent3d::onUnload() {
  _impl->active = false;
  _impl->shape.setActive(false);
  _impl->material.setActive(false);
}

float PhColliderComponent3d::getContactMargin() const {
  return _impl->contactMargin;
}

void PhColliderComponent3d::setContactMargin(float margin) {
  margin = std::max(0.0f, margin);
  if (_impl->contactMargin == margin)
    return;
  _impl->contactMargin = margin;
  notifyPropertyChanged("contactMargin");
}

PhSharedRef<PhPhysicsSettingsResource>
PhColliderComponent3d::getSettings() const {
  return _impl->settings;
}

void PhColliderComponent3d::setSettings(
    PhSharedRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

PhVector3f PhColliderComponent3d::getSurfaceLinearVelocity() const {
  return _impl->surfaceLinearVelocity;
}

void PhColliderComponent3d::setSurfaceLinearVelocity(
    const PhVector3f &velocity) {
  if (_impl->surfaceLinearVelocity == velocity)
    return;
  _impl->surfaceLinearVelocity = velocity;
  notifyPropertyChanged("surfaceLinearVelocity");
}

PhVector3f PhColliderComponent3d::getSurfaceAngularVelocity() const {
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
  PhType<PhColliderComponent3d>("ColliderComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Collider")
      .type_meta(PhMeta::PresetCategory, "Physics")
      .property("shape", &PhColliderComponent3d::getShape,
                &PhColliderComponent3d::setShape)
      .meta(PhMeta::Owned, PhVariant(true))
      .property("material", &PhColliderComponent3d::getMaterial,
                &PhColliderComponent3d::setMaterial)
      .meta(PhMeta::Owned, PhVariant(true))
      .property("contactMargin", &PhColliderComponent3d::getContactMargin,
                &PhColliderComponent3d::setContactMargin)
      .property("settings", &PhColliderComponent3d::getSettings,
                &PhColliderComponent3d::setSettings)
      .property("surfaceLinearVelocity",
                &PhColliderComponent3d::getSurfaceLinearVelocity,
                &PhColliderComponent3d::setSurfaceLinearVelocity)
      .property("surfaceAngularVelocity",
                &PhColliderComponent3d::getSurfaceAngularVelocity,
                &PhColliderComponent3d::setSurfaceAngularVelocity)
      .property("localTransform", &PhColliderComponent3d::getLocalTransform,
                &PhColliderComponent3d::setLocalTransform)
      .property("trigger", &PhColliderComponent3d::isTrigger,
                &PhColliderComponent3d::setTrigger)
      .property("layer", &PhColliderComponent3d::getLayer,
                &PhColliderComponent3d::setLayer)
      .property("mask", &PhColliderComponent3d::getMask,
                &PhColliderComponent3d::setMask);
}
