#include "PhWebCamTextureResource.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhWebCamResource.hpp"

struct PhWebCamTextureResource::Impl {
  PhResourceRef<PhWebCamResource> webcam;
  std::shared_ptr<const PhImage> uploaded;
  // Comparing a counter beats comparing frames: it is an integer, and it stays
  // right even when a pool hands the same buffer back.
  uint64_t uploadedCount = 0;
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

std::shared_ptr<const PhImage> PhWebCamTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhWebCamTextureResource::prepareGpuResources() {
  auto *webcam = _impl->webcam.get();
  if (!webcam)
    return;
  // Acquire first, then compare -- the one rule for every media source (see
  // PhMediaSource::frameCount).
  const PhVideoFrame frame = webcam->acquireFrame();
  const uint64_t count = webcam->frameCount();
  if (count == _impl->uploadedCount)
    return; // nothing new since the last upload

  if (!frame.isValid() || !frame.image)
    return;
  if (uploadImageToGpu(*frame.image)) {
    _impl->uploaded = frame.image;
    _impl->uploadedCount = count;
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
  _impl->uploadedCount = 0;
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhWebCamTextureResource>("WebCamTextureResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("webcam", &PhWebCamTextureResource::getWebCam,
                &PhWebCamTextureResource::setWebCam);
}
