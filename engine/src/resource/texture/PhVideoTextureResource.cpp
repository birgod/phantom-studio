#include "PhVideoTextureResource.hpp"
#include "PhAssetServer.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayerResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTypeRegistry.hpp"

struct PhVideoTextureResource::Impl {
  PhResourceRef<PhMediaPlayerResource> player;
  std::shared_ptr<PhImage> uploaded; // last frame uploaded to the GPU
};

PhVideoTextureResource::PhVideoTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhVideoTextureResource::~PhVideoTextureResource() = default;

void PhVideoTextureResource::setPlayer(
    PhSharedRef<PhMediaPlayerResource> player) {
  if (_impl->player.shared() == player.shared())
    return;
  _impl->player.set(player.shared());
  notifyPropertyChanged("player");
}

PhSharedRef<PhMediaPlayerResource> PhVideoTextureResource::getPlayer() const {
  return _impl->player.shared();
}

bool PhVideoTextureResource::loadSource(const std::string &path) {
  // Instance-backed: `path` is this texture's .res data file. Restore the
  // serialized player reference (and any sampler settings).
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhVideoTextureResource>(), path);
}

void PhVideoTextureResource::prepareGpuResources() {
  if (!_impl->player)
    return;
  if (auto frame = _impl->player->acquireFrame()) {
    if (uploadImageToGpu(*frame))
      _impl->uploaded = std::move(frame);
  }
}

std::shared_ptr<PhImage> PhVideoTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhVideoTextureResource::update() {
  if (!_impl->player)
    return;
  auto frame = _impl->player->acquireFrame();
  if (frame && frame.get() != _impl->uploaded.get()) {
    if (uploadImageToGpu(*frame))
      _impl->uploaded = std::move(frame);
  }
}

void PhVideoTextureResource::onEnable() {
  _impl->player.setActive(true);
  PhTextureResource::onEnable();
}

void PhVideoTextureResource::onDisable() {
  _impl->player.setActive(false);
  _impl->uploaded.reset();
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhVideoTextureResource>("PhVideoTextureResource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("player", &PhVideoTextureResource::getPlayer,
                &PhVideoTextureResource::setPlayer)
      .method("update", &PhVideoTextureResource::update)
      .method("prepareGpuResources",
              &PhVideoTextureResource::prepareGpuResources);
}
