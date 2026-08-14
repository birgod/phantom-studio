#include "PhNdiTextureResource.hpp"
#include "PhNdiSourceResource.hpp"
#include <PhImage.hpp>
#include <PhReflection.hpp>
#include <PhResourceRef.hpp>

struct PhNdiTextureResource::Impl {
  PhResourceRef<PhNdiSourceResource> source;
  std::shared_ptr<PhImage> uploaded;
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

std::shared_ptr<PhImage> PhNdiTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhNdiTextureResource::prepareGpuResources() {
  if (auto *source = _impl->source.get()) {
    if (auto frame = source->acquireFrame()) {
      // The receiver hands out the same frame until a new one arrives; only a
      // new one is worth an upload.
      if (frame != _impl->uploaded && uploadImageToGpu(*frame))
        _impl->uploaded = std::move(frame);
    }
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
