#include "PhMediaPlayerComponent3d.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhReflection.hpp"

struct PhMediaPlayerComponent3d::Impl {
  PhMediaPlayer player; // owned playback core
  bool playOnStart = true;
};

PhMediaPlayerComponent3d::PhMediaPlayerComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhMediaPlayerComponent3d::~PhMediaPlayerComponent3d() = default;

void PhMediaPlayerComponent3d::setSource(
    PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaSourceResource> PhMediaPlayerComponent3d::getSource() const {
  return _impl->player.getSource();
}

PhMediaPlayer &PhMediaPlayerComponent3d::player() { return _impl->player; }
const PhMediaPlayer &PhMediaPlayerComponent3d::player() const {
  return _impl->player;
}

void PhMediaPlayerComponent3d::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhMediaPlayerComponent3d::getLoop() const { return _impl->player.loop(); }

void PhMediaPlayerComponent3d::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhMediaPlayerComponent3d::getVolume() const {
  return _impl->player.volume();
}

void PhMediaPlayerComponent3d::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhMediaPlayerComponent3d::getMute() const { return _impl->player.mute(); }

void PhMediaPlayerComponent3d::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhMediaPlayerComponent3d::isPlaying() const {
  return _impl->player.isPlaying();
}

void PhMediaPlayerComponent3d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhMediaPlayerComponent3d::getPlayOnStart() const {
  return _impl->playOnStart;
}

double PhMediaPlayerComponent3d::duration() const {
  return _impl->player.duration();
}

void PhMediaPlayerComponent3d::play() { _impl->player.play(); }
void PhMediaPlayerComponent3d::pause() { _impl->player.pause(); }
void PhMediaPlayerComponent3d::stop() { _impl->player.stop(); }
void PhMediaPlayerComponent3d::seek(double seconds) {
  _impl->player.seek(seconds);
}

void PhMediaPlayerComponent3d::onLoad() { _impl->player.open(); }
void PhMediaPlayerComponent3d::onUnload() { _impl->player.close(); }

void PhMediaPlayerComponent3d::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhMediaPlayerComponent3d::onStop() { _impl->player.stop(); }

PH_REGISTRATION {
  PhType<PhMediaPlayerComponent3d>("PhMediaPlayerComponent3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta("nodePreset", "Media Player")
      .type_meta("presetCategory", "3D")
      .property("source", &PhMediaPlayerComponent3d::getSource,
                &PhMediaPlayerComponent3d::setSource)
      .property("loop", &PhMediaPlayerComponent3d::getLoop,
                &PhMediaPlayerComponent3d::setLoop)
      .property("volume", &PhMediaPlayerComponent3d::getVolume,
                &PhMediaPlayerComponent3d::setVolume)
      .property("mute", &PhMediaPlayerComponent3d::getMute,
                &PhMediaPlayerComponent3d::setMute)
      .property("playing", &PhMediaPlayerComponent3d::isPlaying,
                &PhMediaPlayerComponent3d::setPlaying)
      .property_meta("transient", true)
      .property("playOnStart", &PhMediaPlayerComponent3d::getPlayOnStart,
                &PhMediaPlayerComponent3d::setPlayOnStart)
      .readonly_property("duration", &PhMediaPlayerComponent3d::duration)
      .method("play", &PhMediaPlayerComponent3d::play)
      .method("pause", &PhMediaPlayerComponent3d::pause)
      .method("stop", &PhMediaPlayerComponent3d::stop)
      .method("seek", &PhMediaPlayerComponent3d::seek);
}
