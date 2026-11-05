#include "PhAudioPlayerComponent2d.hpp"
#include "PhAudioClipResource.hpp"
#include "PhAudioPlayer.hpp"
#include "PhReflection.hpp"
#include <utility>

struct PhAudioPlayerComponent2d::Impl {
  PhAudioPlayer player; // owned playback core
  bool playOnStart = true;
  // Held paused while the node is inactive, and whether to play when it is
  // active again.
  bool suspended = false;
  bool resumePlaying = false;
};

PhAudioPlayerComponent2d::PhAudioPlayerComponent2d()
    : _impl(std::make_unique<Impl>()) {}

PhAudioPlayerComponent2d::~PhAudioPlayerComponent2d() = default;

void PhAudioPlayerComponent2d::setClip(PhSharedRef<PhAudioClipResource> clip) {
  if (_impl->player.getClip().shared() == clip.shared())
    return;
  _impl->player.setClip(clip);
  notifyPropertyChanged("clip");
}

PhSharedRef<PhAudioClipResource> PhAudioPlayerComponent2d::getClip() const {
  return _impl->player.getClip();
}

void PhAudioPlayerComponent2d::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhAudioPlayerComponent2d::getLoop() const { return _impl->player.loop(); }

void PhAudioPlayerComponent2d::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhAudioPlayerComponent2d::getVolume() const {
  return _impl->player.volume();
}

void PhAudioPlayerComponent2d::setBus(const std::string &bus) {
  if (_impl->player.bus() == bus)
    return;
  _impl->player.setBus(bus);
  notifyPropertyChanged("bus");
}
const std::string &PhAudioPlayerComponent2d::getBus() const {
  return _impl->player.bus();
}

void PhAudioPlayerComponent2d::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhAudioPlayerComponent2d::getMute() const { return _impl->player.mute(); }

void PhAudioPlayerComponent2d::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhAudioPlayerComponent2d::isPlaying() const {
  return _impl->player.isPlaying();
}

void PhAudioPlayerComponent2d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhAudioPlayerComponent2d::getPlayOnStart() const {
  return _impl->playOnStart;
}

double PhAudioPlayerComponent2d::duration() const {
  return _impl->player.duration();
}

void PhAudioPlayerComponent2d::play() { _impl->player.play(); }
void PhAudioPlayerComponent2d::pause() { _impl->player.pause(); }
void PhAudioPlayerComponent2d::stop() { _impl->player.stop(); }
void PhAudioPlayerComponent2d::seek(double seconds) {
  _impl->player.seek(seconds);
}

PhTransport *PhAudioPlayerComponent2d::transport() { return &_impl->player; }

void PhAudioPlayerComponent2d::onLoad() { _impl->player.open(); }
void PhAudioPlayerComponent2d::onUnload() { _impl->player.close(); }

void PhAudioPlayerComponent2d::onStart() {
  if (!_impl->playOnStart)
    return;
  if (_impl->suspended)
    _impl->resumePlaying = true;
  else
    _impl->player.play();
}

void PhAudioPlayerComponent2d::onActiveInHierarchyChanged(bool active) {
  if (_impl->suspended == !active)
    return;
  _impl->suspended = !active;
  if (_impl->suspended) {
    _impl->resumePlaying = _impl->player.isPlaying();
    _impl->player.pause();
  } else if (std::exchange(_impl->resumePlaying, false)) {
    _impl->player.play();
  }
}

void PhAudioPlayerComponent2d::onRewind() { _impl->player.seek(0.0); }

void PhAudioPlayerComponent2d::onStop() { _impl->player.stop(); }

PH_REGISTRATION {
  PhType<PhAudioPlayerComponent2d>("AudioPlayerComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Audio Player")
      .type_meta(PhMeta::PresetCategory, "2D")
      .property("clip", &PhAudioPlayerComponent2d::getClip,
                &PhAudioPlayerComponent2d::setClip)
      .meta(PhMeta::NoClaim, true)
      .property("loop", &PhAudioPlayerComponent2d::getLoop,
                &PhAudioPlayerComponent2d::setLoop)
      .property("volume", &PhAudioPlayerComponent2d::getVolume,
                &PhAudioPlayerComponent2d::setVolume)
      .property("mute", &PhAudioPlayerComponent2d::getMute,
                &PhAudioPlayerComponent2d::setMute)
      .property("bus", &PhAudioPlayerComponent2d::getBus,
                &PhAudioPlayerComponent2d::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property("playing", &PhAudioPlayerComponent2d::isPlaying,
                &PhAudioPlayerComponent2d::setPlaying)
      .meta(PhMeta::Transient, true)
      .property("playOnStart", &PhAudioPlayerComponent2d::getPlayOnStart,
                &PhAudioPlayerComponent2d::setPlayOnStart)
      .readonly_property("duration", &PhAudioPlayerComponent2d::duration)
      .method("play", &PhAudioPlayerComponent2d::play)
      .method("pause", &PhAudioPlayerComponent2d::pause)
      .method("stop", &PhAudioPlayerComponent2d::stop)
      .method("seek", &PhAudioPlayerComponent2d::seek);
}
