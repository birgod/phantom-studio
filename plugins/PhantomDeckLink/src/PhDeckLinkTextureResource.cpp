#include "PhDeckLinkTextureResource.hpp"
#include "PhDeckLinkSourceResource.hpp"
#include <PhImage.hpp>
#include <PhReflection.hpp>
#include <PhResourceRef.hpp>

struct PhDeckLinkTextureResource::Impl {
  PhResourceRef<PhDeckLinkSourceResource> source;
  std::shared_ptr<const PhImage> uploaded;
  // Comparing a counter beats comparing frames: it is an integer, and it stays
  // right even when a pool hands the same buffer back.
  uint64_t uploadedCount = 0;
};

PhDeckLinkTextureResource::PhDeckLinkTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhDeckLinkTextureResource::~PhDeckLinkTextureResource() = default;

void PhDeckLinkTextureResource::setSource(
    PhSharedRef<PhDeckLinkSourceResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  _impl->source.set(source.shared());
  _impl->uploaded.reset();
  notifyPropertyChanged("source");
}

PhSharedRef<PhDeckLinkSourceResource>
PhDeckLinkTextureResource::getSource() const {
  return _impl->source.shared();
}

std::shared_ptr<const PhImage>
PhDeckLinkTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhDeckLinkTextureResource::prepareGpuResources() {
  auto *source = _impl->source.get();
  if (!source)
    return;
  // Acquire first, then compare -- the one rule for every media source (see
  // PhMediaSource::frameCount).
  const PhVideoFrame frame = source->acquireFrame();
  const uint64_t count = source->frameCount();
  if (count == _impl->uploadedCount)
    return; // nothing new arrived since the last upload

  if (!frame.isValid() || !frame.image)
    return;
  if (uploadImageToGpu(*frame.image)) {
    _impl->uploaded = frame.image;
    _impl->uploadedCount = count;
  }
}

void PhDeckLinkTextureResource::update() { prepareGpuResources(); }

void PhDeckLinkTextureResource::onEnable() {
  _impl->source.setActive(true);
  PhTextureResource::onEnable();
}

void PhDeckLinkTextureResource::onDisable() {
  _impl->source.setActive(false);
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhDeckLinkTextureResource>("DeckLinkTextureResource")
      .module("DeckLink")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("source", &PhDeckLinkTextureResource::getSource,
                &PhDeckLinkTextureResource::setSource);
}
