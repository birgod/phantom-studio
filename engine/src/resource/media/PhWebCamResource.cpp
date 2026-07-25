#include "PhWebCamResource.hpp"
#include "PhReflection.hpp"
#include "PhWebCam.hpp"

struct PhWebCamResource::Impl {
  PhWebCam webcam;
};

PhWebCamResource::PhWebCamResource() : _impl(std::make_unique<Impl>()) {}

PhWebCamResource::~PhWebCamResource() { disable(); }

void PhWebCamResource::setDeviceName(const std::string &name) {
  _impl->webcam.setDeviceName(name);
  notifyPropertyChanged("deviceName");
}

std::string PhWebCamResource::getDeviceName() const {
  return _impl->webcam.getDeviceName();
}

void PhWebCamResource::setFormatKey(const std::string &key) {
  _impl->webcam.setFormatKey(key);
  notifyPropertyChanged("formatKey");
}

std::string PhWebCamResource::getFormatKey() const {
  return _impl->webcam.getFormatKey();
}

std::string PhWebCamResource::getDeviceListStr() const {
  return _impl->webcam.getDeviceListStr();
}

std::string PhWebCamResource::getFormatListStr() const {
  return _impl->webcam.getFormatListStr();
}

bool PhWebCamResource::isCapturing() const {
  return _impl->webcam.isCapturing();
}

bool PhWebCamResource::hasPermission() const {
  return _impl->webcam.hasPermission();
}

std::shared_ptr<PhImage> PhWebCamResource::acquireFrame() const {
  return _impl->webcam.acquireFrame();
}

void PhWebCamResource::onEnable() { _impl->webcam.open(); }

void PhWebCamResource::onDisable() { _impl->webcam.close(); }

PH_REGISTRATION {
  PhType<PhWebCamResource>("PhWebCamResource")
      .module("Phantom.Resource")
      .type_meta(PhMeta::Category, "Media")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::AssetKind, "media")
      .type_meta(PhMeta::AssetPreview, "webcam")
      .type_meta(PhMeta::AssetIcon, "player-play")
      .type_meta(PhMeta::AssetColor, "#4fc1ff")
      .method("getDeviceListStr", &PhWebCamResource::getDeviceListStr)
      .method("getFormatListStr", &PhWebCamResource::getFormatListStr)
      .property("deviceName", &PhWebCamResource::getDeviceName,
                &PhWebCamResource::setDeviceName)
      .property_meta("options_method", "getDeviceListStr")
      .property("formatKey", &PhWebCamResource::getFormatKey,
                &PhWebCamResource::setFormatKey)
      .property_meta("options_method", "getFormatListStr")
      .readonly_property("isCapturing", &PhWebCamResource::isCapturing)
      .readonly_property("hasPermission", &PhWebCamResource::hasPermission);
}
