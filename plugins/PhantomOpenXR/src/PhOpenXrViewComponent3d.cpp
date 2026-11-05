#include "PhOpenXrViewComponent3d.hpp"
#include "PhOpenXrDeviceResource.hpp"
#include <PhEngine.hpp>
#include <PhMeta.hpp>
#include <PhNode3d.hpp>
#include <PhReflection.hpp>
#include <PhResourceClaim.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <algorithm>

struct PhOpenXrViewComponent3d::Impl {
  PhResourceClaim<PhOpenXrDeviceResource> device;
  float nearPlane = 0.05f;
  float farPlane = 1000.0f;
  // What the device was last told, to tell it only of a change.
  PhOpenXrDeviceResource *attached = nullptr;
  std::string attachedNode;
  float attachedNear = 0.0f;
  float attachedFar = 0.0f;

  void detach() {
    if (attached)
      attached->detachView(attachedNode);
    attached = nullptr;
  }
};

PhOpenXrViewComponent3d::PhOpenXrViewComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhOpenXrViewComponent3d::~PhOpenXrViewComponent3d() {
  // The reference is dropped with the Impl: last of all.
  _impl->detach();
}

PhSharedRef<PhOpenXrDeviceResource> PhOpenXrViewComponent3d::getDevice() const {
  return _impl->device.shared();
}

void PhOpenXrViewComponent3d::setDevice(
    PhSharedRef<PhOpenXrDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->detach();
  _impl->device.set(device.shared());
  notifyPropertyChanged("device");
}

float PhOpenXrViewComponent3d::getNearPlane() const { return _impl->nearPlane; }
void PhOpenXrViewComponent3d::setNearPlane(float nearPlane) {
  _impl->nearPlane = std::max(nearPlane, 0.001f);
  notifyPropertyChanged("nearPlane");
}
float PhOpenXrViewComponent3d::getFarPlane() const { return _impl->farPlane; }
void PhOpenXrViewComponent3d::setFarPlane(float farPlane) {
  _impl->farPlane = std::max(farPlane, _impl->nearPlane * 2.0f);
  notifyPropertyChanged("farPlane");
}

std::string PhOpenXrViewComponent3d::getStatus() const {
  auto *device = _impl->device.get();
  return device ? device->getStatus() : std::string("Choose a headset.");
}

bool PhOpenXrViewComponent3d::hasLiveContent() const { return false; }

void PhOpenXrViewComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  auto *device = _impl->device.get();
  PhNode3d *node = getNode();
  const bool wanted =
      device && node && isEnabled() && node->isActiveInHierarchy();
  if (!wanted) {
    _impl->detach();
    return;
  }
  if (_impl->attached == device && _impl->attachedNode == node->getId() &&
      _impl->attachedNear == _impl->nearPlane &&
      _impl->attachedFar == _impl->farPlane)
    return;
  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  auto runtime = scenes ? scenes->findRuntimeForObject(getId()) : nullptr;
  if (!runtime)
    return; // not in a scene that is running anywhere, yet
  _impl->detach();
  device->attachView(runtime, node->getId(), _impl->nearPlane, _impl->farPlane);
  _impl->attached = device;
  _impl->attachedNode = node->getId();
  _impl->attachedNear = _impl->nearPlane;
  _impl->attachedFar = _impl->farPlane;
}

void PhOpenXrViewComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->device.setActive(true);
}

void PhOpenXrViewComponent3d::onUnload() {
  _impl->detach();
  _impl->device.setActive(false);
  PhComponent3d::onUnload();
}

void PhOpenXrViewComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->detach();
}

PH_REGISTRATION {
  PhType<PhOpenXrViewComponent3d>("OpenXrViewComponent3d")
      .module("OpenXR")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("label", std::string("OpenXR View"))
      .type_meta(PhMeta::PresetCategory, "Camera")
      .type_meta(PhMeta::Unique, true)
      .property("device", &PhOpenXrViewComponent3d::getDevice,
                &PhOpenXrViewComponent3d::setDevice)
      .meta(PhMeta::Description, "The headset this scene is shown in.")
      .property("nearPlane", &PhOpenXrViewComponent3d::getNearPlane,
                &PhOpenXrViewComponent3d::setNearPlane)
      .meta(PhMeta::Min, 0.001)
      .property("farPlane", &PhOpenXrViewComponent3d::getFarPlane,
                &PhOpenXrViewComponent3d::setFarPlane)
      .readonly_property("status", &PhOpenXrViewComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
