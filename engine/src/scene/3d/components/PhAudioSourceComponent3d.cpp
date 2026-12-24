#include "scene/3d/components/PhAudioSourceComponent3d.hpp"

#include "PhEngine.hpp"
#include "audio/PhAudioPlayer.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "audio/device/PhSpatialAudioSource.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPaceRegistration.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhAudioListenerComponent3d.hpp"

#include <cmath>

namespace {

PhVector3f worldPos(const PhMatrix4f &m) { return {m(0, 3), m(1, 3), m(2, 3)}; }

// The scene's listener, or null. First in document order wins, the same rule
// the environment follows and for the same reason.
PhAudioListenerComponent3d *findListener(PhNode3d *node) {
  if (!node || !node->isActiveInHierarchy())
    return nullptr;
  for (auto *listener : node->getComponents<PhAudioListenerComponent3d>())
    if (listener && listener->isEnabled())
      return listener;
  for (size_t i = 0; i < node->childCount(); ++i)
    if (auto *found = findListener(node->getChild(i)))
      return found;
  return nullptr;
}

} // namespace

struct PhAudioSourceComponent3d::Impl {
  PhAudioPlayer player;
  bool playOnStart = true;
  std::unique_ptr<PhSpatialAudioSource> placed;
  PhAudioServer *server = nullptr;
  std::string bus;
  bool headphones = false;

  // Put the player's voice in the mix, panned across the bus it names. Built
  // at that bus's width, since the speakers a sound is placed among are the
  // bus's channels.
  void place() {
    unplace();
    if (!server || !player.voice())
      return;
    placed = std::make_unique<PhSpatialAudioSource>(
        player.voice(), server->format().sampleRate, server->busChannels(bus),
        headphones);
    server->addSource(placed.get(), bus);
  }

  // The placed source reads the player's voice, so it leaves the mixer first.
  void unplace() {
    if (server && placed)
      server->removeSource(placed.get());
    placed.reset();
  }
};

PhAudioSourceComponent3d::PhAudioSourceComponent3d()
    : _impl(std::make_unique<Impl>()) {
  // The player builds the voice; what reaches the mixer is the placed version.
  _impl->player.setAutoRegister(false);
}

PhAudioSourceComponent3d::~PhAudioSourceComponent3d() = default;

void PhAudioSourceComponent3d::setClip(PhRef<PhAudioClipResource> clip) {
  if (_impl->player.clip().shared() == clip.shared())
    return;
  _impl->player.setClip(clip);
  notifyPropertyChanged("clip");
}

PhRef<PhAudioClipResource> PhAudioSourceComponent3d::clip() const {
  return _impl->player.clip();
}

void PhAudioSourceComponent3d::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhAudioSourceComponent3d::loop() const { return _impl->player.loop(); }

void PhAudioSourceComponent3d::onPaceChanged(const PhPlayPace &pace,
                                             const char *property) {
  pace.applyTo(_impl->player);
  notifyPropertyChanged(property);
}

const PhTransport *PhAudioSourceComponent3d::pacedPlayer() const {
  return &_impl->player;
}

void PhAudioSourceComponent3d::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhAudioSourceComponent3d::volume() const {
  return _impl->player.volume();
}

void PhAudioSourceComponent3d::setBus(const std::string &bus) {
  if (_impl->bus == bus)
    return;
  _impl->bus = bus;
  if (_impl->placed)
    _impl->place();
  notifyPropertyChanged("bus");
}
const std::string &PhAudioSourceComponent3d::bus() const { return _impl->bus; }

void PhAudioSourceComponent3d::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhAudioSourceComponent3d::mute() const { return _impl->player.mute(); }

void PhAudioSourceComponent3d::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
}
bool PhAudioSourceComponent3d::isPlaying() const {
  return _impl->player.playbackState() == PhPlaybackState::Playing;
}

void PhAudioSourceComponent3d::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhAudioSourceComponent3d::playOnStart() const {
  return _impl->playOnStart;
}

double PhAudioSourceComponent3d::duration() const {
  return _impl->player.duration();
}

void PhAudioSourceComponent3d::play() { _impl->player.play(); }
void PhAudioSourceComponent3d::pause() { _impl->player.pause(); }
void PhAudioSourceComponent3d::stop() { _impl->player.stop(); }
void PhAudioSourceComponent3d::seek(double seconds) {
  _impl->player.seek(seconds);
}

PhTransport *PhAudioSourceComponent3d::transport() { return &_impl->player; }

void PhAudioSourceComponent3d::onLoad() {
  _impl->player.open();

  _impl->server = PhEngine::instance().findSubsystem<PhAudioServer>();
  _impl->place();
}

void PhAudioSourceComponent3d::onUnload() {
  _impl->unplace();
  _impl->server = nullptr;
  _impl->player.close();
}

void PhAudioSourceComponent3d::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhAudioSourceComponent3d::onStop() { _impl->player.stop(); }

void PhAudioSourceComponent3d::onUpdate(double deltaTime) {
  (void)deltaTime;
  if (!_impl->placed || !node())
    return;

  auto *scene = dynamic_cast<PhScene3d *>(node()->scene());
  PhAudioListenerComponent3d *listener =
      scene ? findListener(scene->rootNode()) : nullptr;

  // Put on or taken off, they are another way of placing it.
  if (const bool headphones = listener && listener->headphones();
      headphones != _impl->headphones) {
    _impl->headphones = headphones;
    _impl->place();
    if (!_impl->placed)
      return;
  }

  const PhVector3f source = worldPos(node()->worldMatrix());

  // No listener means no ears: the sound is where it is, but there is nowhere
  // for it to arrive, so it plays flat rather than guessing at a position.
  if (!listener || !listener->node()) {
    _impl->placed->setPosition(0.0f, 0.0f, 1.0f, 1.0f);
    return;
  }

  // Into the listener's frame. Y up, Z forward, X right (left handed), so an
  // azimuth of zero is straight ahead and a quarter turn is to the right.
  const PhMatrix4f m = listener->node()->worldMatrix().inverse();
  const float sx = source.x(), sy = source.y(), sz = source.z();
  const float x = m(0, 0) * sx + m(0, 1) * sy + m(0, 2) * sz + m(0, 3);
  const float y = m(1, 0) * sx + m(1, 1) * sy + m(1, 2) * sz + m(1, 3);
  const float z = m(2, 0) * sx + m(2, 1) * sy + m(2, 2) * sz + m(2, 3);

  const float distance = std::sqrt(x * x + y * y + z * z);
  const float azimuth = std::atan2(x, z);
  const float elevation = distance > 0.0f ? std::asin(y / distance) : 0.0f;

  _impl->placed->setPosition(azimuth, elevation, distance, 1.0f);
}

PH_REGISTRATION {
  PhType<PhAudioSourceComponent3d> type("AudioSourceComponent3d");
  type.module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Category, "Audio")
      .property("clip", &PhAudioSourceComponent3d::clip,
                &PhAudioSourceComponent3d::setClip)
      .meta(PhMeta::NoLease)
      .property("loop", &PhAudioSourceComponent3d::loop,
                &PhAudioSourceComponent3d::setLoop);
  phRegisterPace(type);
  type.property("volume", &PhAudioSourceComponent3d::volume,
                &PhAudioSourceComponent3d::setVolume)
      .property("mute", &PhAudioSourceComponent3d::mute,
                &PhAudioSourceComponent3d::setMute)
      .property("bus", &PhAudioSourceComponent3d::bus,
                &PhAudioSourceComponent3d::setBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix this is heard on. Empty is the master mix.")
      .property("playOnStart", &PhAudioSourceComponent3d::playOnStart,
                &PhAudioSourceComponent3d::setPlayOnStart)
      .property("playing", &PhAudioSourceComponent3d::isPlaying,
                &PhAudioSourceComponent3d::setPlaying)
      .readOnlyProperty("duration", &PhAudioSourceComponent3d::duration);
}
