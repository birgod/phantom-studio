#include "PhVideoTexture.hpp"
#include "PhAssetServer.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayer.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTypeRegistry.hpp"

struct PhVideoTexture::Impl {
  PhResourceRef<PhMediaPlayer> player;
  std::shared_ptr<PhImage> uploaded; // last frame uploaded to the GPU
};

PhVideoTexture::PhVideoTexture() : _impl(std::make_unique<Impl>()) {}

PhVideoTexture::~PhVideoTexture() = default;

void PhVideoTexture::setPlayer(PhSharedRef<PhMediaPlayer> player) {
  if (_impl->player.shared() == player.shared())
    return;
  _impl->player.set(player.shared());
  notifyPropertyChanged("player");
}

PhSharedRef<PhMediaPlayer> PhVideoTexture::getPlayer() const {
  return _impl->player.shared();
}

bool PhVideoTexture::loadSource(const std::string &path) {
  // Instance-backed: `path` is this texture's .res data file. Restore the
  // serialized player reference (and any sampler settings).
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhVideoTexture>(), path);
}

void PhVideoTexture::prepareGpuResources() {
  if (!_impl->player)
    return;
  if (auto frame = _impl->player->acquireFrame()) {
    if (uploadImageToGpu(*frame))
      _impl->uploaded = std::move(frame);
  }
}

std::shared_ptr<PhImage> PhVideoTexture::acquireImage() const {
  return _impl->uploaded;
}

void PhVideoTexture::update() {
  if (!_impl->player)
    return;
  auto frame = _impl->player->acquireFrame();
  if (frame && frame.get() != _impl->uploaded.get()) {
    if (uploadImageToGpu(*frame))
      _impl->uploaded = std::move(frame);
  }
}

void PhVideoTexture::onEnable() {
  _impl->player.setActive(true);
  PhTexture::onEnable();
}

void PhVideoTexture::onDisable() {
  _impl->player.setActive(false);
  _impl->uploaded.reset();
  PhTexture::onDisable();
}

PH_REGISTRATION {
  PhType<PhVideoTexture>("PhVideoTexture")
      .constructor<>()
      .base_class<PhTexture>()
      .property("player", &PhVideoTexture::getPlayer,
                &PhVideoTexture::setPlayer)
      .method("update", &PhVideoTexture::update)
      .method("prepareGpuResources", &PhVideoTexture::prepareGpuResources);
}
