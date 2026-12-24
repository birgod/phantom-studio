#include "scene/composite/components/PhAudioPlayerLayerComponent.hpp"

#include "audio/PhAudioPlayer.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPaceRegistration.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "scene/PhSceneMeta.hpp"

#include <utility>

struct PhAudioPlayerLayerComponent::Impl {
  PhAudioPlayer player; // owned playback core
  bool playOnStart = true;
  // Held paused while the node is inactive, and whether to play when it is
  // active again.
  bool suspended = false;
  bool resumePlaying = false;
};

PhAudioPlayerLayerComponent::PhAudioPlayerLayerComponent()
    : _impl(std::make_unique<Impl>()) {}

PhAudioPlayerLayerComponent::~PhAudioPlayerLayerComponent() = default;

void PhAudioPlayerLayerComponent::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->player.clip().shared() == clip.shared())
    return;
  _impl->player.setClip(clip);
  notifyPropertyChanged("clip");
}

PhRef<PhAudioClipResource> PhAudioPlayerLayerComponent::clip() const {
  return _impl->player.clip();
}

void PhAudioPlayerLayerComponent::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhAudioPlayerLayerComponent::loop() const { return _impl->player.loop(); }

void PhAudioPlayerLayerComponent::onPaceChanged(const PhPlayPace &pace,
                                                const char *property) {
  pace.applyTo(_impl->player);
  notifyPropertyChanged(property);
}

const PhTransport *PhAudioPlayerLayerComponent::pacedPlayer() const {
  return &_impl->player;
}

void PhAudioPlayerLayerComponent::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhAudioPlayerLayerComponent::volume() const {
  return _impl->player.volume();
}

void PhAudioPlayerLayerComponent::setBus(const std::string &bus) {
  if (_impl->player.bus() == bus)
    return;
  _impl->player.setBus(bus);
  notifyPropertyChanged("bus");
}
const std::string &PhAudioPlayerLayerComponent::bus() const {
  return _impl->player.bus();
}

void PhAudioPlayerLayerComponent::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhAudioPlayerLayerComponent::mute() const { return _impl->player.mute(); }

void PhAudioPlayerLayerComponent::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhAudioPlayerLayerComponent::isPlaying() const {
  return _impl->player.isPlaying();
}

void PhAudioPlayerLayerComponent::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhAudioPlayerLayerComponent::playOnStart() const {
  return _impl->playOnStart;
}

double PhAudioPlayerLayerComponent::duration() const {
  return _impl->player.duration();
}

void PhAudioPlayerLayerComponent::play() { _impl->player.play(); }
void PhAudioPlayerLayerComponent::pause() { _impl->player.pause(); }
void PhAudioPlayerLayerComponent::stop() { _impl->player.stop(); }
void PhAudioPlayerLayerComponent::seek(double seconds) {
  _impl->player.seek(seconds);
}

PhTransport *PhAudioPlayerLayerComponent::transport() { return &_impl->player; }

void PhAudioPlayerLayerComponent::onLoad() { _impl->player.open(); }
void PhAudioPlayerLayerComponent::onUnload() { _impl->player.close(); }

void PhAudioPlayerLayerComponent::onStart() {
  if (!_impl->playOnStart)
    return;
  if (_impl->suspended)
    _impl->resumePlaying = true;
  else
    _impl->player.play();
}

void PhAudioPlayerLayerComponent::onActiveInHierarchyChanged(bool active) {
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

void PhAudioPlayerLayerComponent::onRewind() { _impl->player.seek(0.0); }

void PhAudioPlayerLayerComponent::onStop() { _impl->player.stop(); }

PH_REGISTRATION {
  PhType<PhAudioPlayerLayerComponent> type("AudioPlayerLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Audio Player")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .property("clip", &PhAudioPlayerLayerComponent::clip,
                &PhAudioPlayerLayerComponent::setClip)
      .meta(PhMeta::NoLease)
      .property("loop", &PhAudioPlayerLayerComponent::loop,
                &PhAudioPlayerLayerComponent::setLoop);
  phRegisterPace(type);
  type.property("volume", &PhAudioPlayerLayerComponent::volume,
                &PhAudioPlayerLayerComponent::setVolume)
      .property("mute", &PhAudioPlayerLayerComponent::mute,
                &PhAudioPlayerLayerComponent::setMute)
      .property("bus", &PhAudioPlayerLayerComponent::bus,
                &PhAudioPlayerLayerComponent::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property("playing", &PhAudioPlayerLayerComponent::isPlaying,
                &PhAudioPlayerLayerComponent::setPlaying)
      .meta(PhMeta::Transient)
      .property("playOnStart", &PhAudioPlayerLayerComponent::playOnStart,
                &PhAudioPlayerLayerComponent::setPlayOnStart)
      .readOnlyProperty("duration", &PhAudioPlayerLayerComponent::duration)
      .method("play", &PhAudioPlayerLayerComponent::play)
      .method("pause", &PhAudioPlayerLayerComponent::pause)
      .method("stop", &PhAudioPlayerLayerComponent::stop)
      .method("seek", &PhAudioPlayerLayerComponent::seek);
}
