#include "PhNdiTextureResource.hpp"
#include "PhNdiSourceResource.hpp"
#include <PhImage.hpp>
#include <PhReflection.hpp>
#include <PhResourceRef.hpp>

struct PhNdiTextureResource::Impl {
  PhResourceRef<PhNdiSourceResource> source;
  std::shared_ptr<const PhImage> uploaded;
  // What was uploaded last. Comparing a counter beats comparing frames: it is
  // an integer, and it stays right even when a pool hands the same buffer back.
  uint64_t uploadedCount = 0;
};

PhNdiTextureResource::PhNdiTextureResource() : _impl(std::make_unique<Impl>()) {}

PhNdiTextureResource::~PhNdiTextureResource() = default;

void PhNdiTextureResource::setSource(PhSharedRef<PhNdiSourceResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  _impl->source.set(source.shared());
  _impl->uploaded.reset();
  notifyPropertyChanged("source");
}

PhSharedRef<PhNdiSourceResource> PhNdiTextureResource::getSource() const {
  return _impl->source.shared();
}

std::shared_ptr<const PhImage> PhNdiTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhNdiTextureResource::prepareGpuResources() {
  auto *source = _impl->source.get();
  if (!source)
    return;
  // Acquire first, then compare -- the one rule for every media source (see
  // PhMediaSource::frameCount).
  const PhVideoFrame frame = source->acquireFrame();
  const uint64_t count = source->frameCount();
  if (count == _impl->uploadedCount)
    return; // nothing new arrived since the last upload

  // Pooled frames are backed by an image, which is the path that already knows
  // how to upload every format the engine has.
  if (!frame.isValid() || !frame.image)
    return;
  if (uploadImageToGpu(*frame.image)) {
    _impl->uploaded = frame.image;
    _impl->uploadedCount = count;
  }
}

void PhNdiTextureResource::update() { prepareGpuResources(); }

void PhNdiTextureResource::onEnable() {
  _impl->source.setActive(true);
  PhTextureResource::onEnable();
}

void PhNdiTextureResource::onDisable() {
  _impl->source.setActive(false);
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhNdiTextureResource>("NdiTextureResource")
      .module("NDI")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("source", &PhNdiTextureResource::getSource,
                &PhNdiTextureResource::setSource);
}
