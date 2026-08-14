#include "PhDeckLinkTextureResource.hpp"
#include "PhDeckLinkSourceResource.hpp"
#include <PhImage.hpp>
#include <PhReflection.hpp>
#include <PhResourceRef.hpp>

struct PhDeckLinkTextureResource::Impl {
  PhResourceRef<PhDeckLinkSourceResource> source;
  std::shared_ptr<PhImage> uploaded;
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

std::shared_ptr<PhImage> PhDeckLinkTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhDeckLinkTextureResource::prepareGpuResources() {
  if (auto *source = _impl->source.get()) {
    if (auto frame = source->acquireFrame()) {
      // The capture hands out the same frame until a new one arrives; only a
      // new one is worth an upload.
      if (frame != _impl->uploaded && uploadImageToGpu(*frame))
        _impl->uploaded = std::move(frame);
    }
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
