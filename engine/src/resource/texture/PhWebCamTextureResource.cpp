#include "PhWebCamTextureResource.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhWebCamResource.hpp"

struct PhWebCamTextureResource::Impl {
  PhResourceRef<PhWebCamResource> webcam;
  std::shared_ptr<PhImage> uploaded;
};

PhWebCamTextureResource::PhWebCamTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhWebCamTextureResource::~PhWebCamTextureResource() = default;

void PhWebCamTextureResource::setWebCam(PhSharedRef<PhWebCamResource> webcam) {
  if (_impl->webcam.shared() == webcam.shared())
    return;
  _impl->webcam.set(webcam.shared());
  _impl->uploaded.reset();
  notifyPropertyChanged("webcam");
}

PhSharedRef<PhWebCamResource> PhWebCamTextureResource::getWebCam() const {
  return _impl->webcam.shared();
}

std::shared_ptr<PhImage> PhWebCamTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhWebCamTextureResource::prepareGpuResources() {
  if (auto *webcam = _impl->webcam.get()) {
    if (auto frame = webcam->acquireFrame()) {
      if (uploadImageToGpu(*frame))
        _impl->uploaded = std::move(frame);
    }
  }
}

void PhWebCamTextureResource::update() { prepareGpuResources(); }

void PhWebCamTextureResource::onEnable() {
  _impl->webcam.setActive(true);
  PhTextureResource::onEnable();
}

void PhWebCamTextureResource::onDisable() {
  _impl->webcam.setActive(false);
  _impl->uploaded.reset();
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhWebCamTextureResource>("PhWebCamTextureResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("webcam", &PhWebCamTextureResource::getWebCam,
                &PhWebCamTextureResource::setWebCam);
}
