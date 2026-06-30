#include "PhMediaPlayerComponent2d.hpp"
#include "PhMediaPlayerResource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"

struct PhMediaPlayerComponent2d::Impl {
  PhResourceRef<PhMediaPlayerResource> player;
  bool playOnStart = true;
};

PhMediaPlayerComponent2d::PhMediaPlayerComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhMediaPlayerComponent2d::~PhMediaPlayerComponent2d() = default;

void PhMediaPlayerComponent2d::setPlayer(
    PhSharedRef<PhMediaPlayerResource> player) {
  if (_impl->player.shared() == player.shared())
    return;
  _impl->player.set(player.shared());
  notifyPropertyChanged("player");
}

PhSharedRef<PhMediaPlayerResource> PhMediaPlayerComponent2d::getPlayer() const {
  return _impl->player.shared();
}

void PhMediaPlayerComponent2d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

bool PhMediaPlayerComponent2d::getPlayOnStart() const {
  return _impl->playOnStart;
}

void PhMediaPlayerComponent2d::onLoad() { _impl->player.setActive(true); }

void PhMediaPlayerComponent2d::onUnload() { _impl->player.setActive(false); }

void PhMediaPlayerComponent2d::onStart() {
  if (_impl->playOnStart && _impl->player)
    _impl->player->play();
}

void PhMediaPlayerComponent2d::onStop() {
  if (_impl->player)
    _impl->player->stop();
}

PH_REGISTRATION {
  PhType<PhMediaPlayerComponent2d>("PhMediaPlayerComponent2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta("nodePreset", "Media Player")
      .type_meta("presetCategory", "2D")
      .property("player", &PhMediaPlayerComponent2d::getPlayer,
                &PhMediaPlayerComponent2d::setPlayer)
      .property("playOnStart", &PhMediaPlayerComponent2d::getPlayOnStart,
                &PhMediaPlayerComponent2d::setPlayOnStart);
}
