#include "PhWebCamResource.hpp"
#include "PhReflection.hpp"
#include "PhWebCam.hpp"
#include "PhWebCamDevices.hpp"

struct PhWebCamResource::Impl {
  // The settings live here rather than in the camera: the camera is shared and
  // only exists while this resource is enabled, but a device can be chosen (and
  // saved) long before anything opens it.
  std::string deviceName;
  std::string formatKey;
  std::shared_ptr<PhWebCam> webcam;

  void reopenIfOpen() {
    if (!webcam)
      return;
    // Let the old camera go first: holding both would keep an exclusive device
    // open while asking for it again.
    webcam.reset();
    PhWebCamDevices::collect();
    webcam = PhWebCamDevices::acquire(deviceName, formatKey);
  }
};

PhWebCamResource::PhWebCamResource() : _impl(std::make_unique<Impl>()) {}

PhWebCamResource::~PhWebCamResource() { disable(); }

void PhWebCamResource::setDeviceName(const std::string &name) {
  if (_impl->deviceName == name)
    return;
  _impl->deviceName = name;
  _impl->reopenIfOpen();
  notifyPropertyChanged("deviceName");
}

std::string PhWebCamResource::getDeviceName() const {
  return _impl->deviceName;
}

void PhWebCamResource::setFormatKey(const std::string &key) {
  if (_impl->formatKey == key)
    return;
  _impl->formatKey = key;
  _impl->reopenIfOpen();
  notifyPropertyChanged("formatKey");
}

std::string PhWebCamResource::getFormatKey() const { return _impl->formatKey; }

std::string PhWebCamResource::getDeviceListStr() const {
  return PhWebCam::listDevices();
}

std::string PhWebCamResource::getFormatListStr() const {
  return PhWebCam::listFormats(_impl->deviceName);
}

bool PhWebCamResource::isCapturing() const {
  return _impl->webcam && _impl->webcam->isCapturing();
}

bool PhWebCamResource::hasPermission() const {
  return _impl->webcam && _impl->webcam->hasPermission();
}

uint64_t PhWebCamResource::frameCount() const {
  return _impl->webcam ? _impl->webcam->frameCount() : 0;
}

PhVideoFrame PhWebCamResource::acquireFrame() const {
  return _impl->webcam ? _impl->webcam->acquireFrame() : PhVideoFrame{};
}

std::shared_ptr<PhMediaSource> PhWebCamResource::openSource() {
  // The capture itself, not a copy of it: PhWebCam is already the source, and
  // sharing it is the point -- one device, one stream of frames. Null until the
  // resource is enabled, which is when there is a device to speak of.
  return _impl->webcam;
}

void PhWebCamResource::onEnable() {
  // Shared by device and format, so two resources naming one camera get one
  // capture rather than fighting over the device.
  _impl->webcam = PhWebCamDevices::acquire(_impl->deviceName, _impl->formatKey);
}

void PhWebCamResource::onDisable() {
  _impl->webcam.reset();
  PhWebCamDevices::collect();
}

PH_REGISTRATION {
  PhType<PhWebCamResource>("WebCamResource")
      .module("Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhMediaResource>()
      .type_meta(PhMeta::AssetKind, "media")
      .type_meta(PhMeta::AssetPreview, "webcam")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .method("getDeviceListStr", &PhWebCamResource::getDeviceListStr)
      .method("getFormatListStr", &PhWebCamResource::getFormatListStr)
      .property("deviceName", &PhWebCamResource::getDeviceName,
                &PhWebCamResource::setDeviceName)
      .meta("options_method", "getDeviceListStr")
      .property("formatKey", &PhWebCamResource::getFormatKey,
                &PhWebCamResource::setFormatKey)
      .meta("options_method", "getFormatListStr")
      .readonly_property("isCapturing", &PhWebCamResource::isCapturing)
      .readonly_property("hasPermission", &PhWebCamResource::hasPermission);
}
