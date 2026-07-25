#include "PhVideoTextureResource.hpp"
#include "PhAssetServer.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhReflection.hpp"
#include "PhTypeRegistry.hpp"

struct PhVideoTextureResource::Impl {
  PhMediaPlayer player;              // owned playback core
  std::shared_ptr<PhImage> uploaded; // last frame uploaded to the GPU
};

PhVideoTextureResource::PhVideoTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhVideoTextureResource::~PhVideoTextureResource() = default;

void PhVideoTextureResource::setSource(
    PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaSourceResource> PhVideoTextureResource::getSource() const {
  return _impl->player.getSource();
}

PhMediaPlayer &PhVideoTextureResource::player() { return _impl->player; }
const PhMediaPlayer &PhVideoTextureResource::player() const {
  return _impl->player;
}

void PhVideoTextureResource::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhVideoTextureResource::getLoop() const { return _impl->player.loop(); }

void PhVideoTextureResource::setAutoPlay(bool autoPlay) {
  if (_impl->player.autoPlay() == autoPlay)
    return;
  _impl->player.setAutoPlay(autoPlay);
  notifyPropertyChanged("autoPlay");
}
bool PhVideoTextureResource::getAutoPlay() const {
  return _impl->player.autoPlay();
}

void PhVideoTextureResource::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhVideoTextureResource::getVolume() const {
  return _impl->player.volume();
}

void PhVideoTextureResource::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhVideoTextureResource::getMute() const { return _impl->player.mute(); }

void PhVideoTextureResource::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhVideoTextureResource::isPlaying() const {
  return _impl->player.isPlaying();
}
double PhVideoTextureResource::duration() const {
  return _impl->player.duration();
}

void PhVideoTextureResource::play() { _impl->player.play(); }
void PhVideoTextureResource::pause() { _impl->player.pause(); }
void PhVideoTextureResource::stop() { _impl->player.stop(); }
void PhVideoTextureResource::seek(double seconds) {
  _impl->player.seek(seconds);
}

bool PhVideoTextureResource::loadSource(const std::string &path) {
  // Instance-backed: `path` is this texture's .res data file. Restore the
  // serialized source reference (and any sampler settings).
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhVideoTextureResource>(), path);
}

void PhVideoTextureResource::prepareGpuResources() {
  if (auto frame = _impl->player.acquireFrame()) {
    if (uploadImageToGpu(*frame))
      _impl->uploaded = std::move(frame);
  }
}

std::shared_ptr<PhImage> PhVideoTextureResource::acquireImage() const {
  return _impl->uploaded;
}

void PhVideoTextureResource::update() {
  auto frame = _impl->player.acquireFrame();
  if (frame && frame.get() != _impl->uploaded.get()) {
    if (uploadImageToGpu(*frame))
      _impl->uploaded = std::move(frame);
  }
}

void PhVideoTextureResource::onEnable() {
  _impl->player.open();
  PhTextureResource::onEnable();
}

void PhVideoTextureResource::onDisable() {
  _impl->player.close();
  _impl->uploaded.reset();
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhVideoTextureResource>("PhVideoTextureResource")
      .module("Phantom.Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("source", &PhVideoTextureResource::getSource,
                &PhVideoTextureResource::setSource)
      .property("loop", &PhVideoTextureResource::getLoop,
                &PhVideoTextureResource::setLoop)
      .property("autoPlay", &PhVideoTextureResource::getAutoPlay,
                &PhVideoTextureResource::setAutoPlay)
      .property("volume", &PhVideoTextureResource::getVolume,
                &PhVideoTextureResource::setVolume)
      .property("mute", &PhVideoTextureResource::getMute,
                &PhVideoTextureResource::setMute)
      .property("playing", &PhVideoTextureResource::isPlaying,
                &PhVideoTextureResource::setPlaying)
      .property_meta(PhMeta::Transient, true) // runtime state, not persisted
      .readonly_property("duration", &PhVideoTextureResource::duration)
      .method("play", &PhVideoTextureResource::play)
      .method("pause", &PhVideoTextureResource::pause)
      .method("stop", &PhVideoTextureResource::stop)
      .method("seek", &PhVideoTextureResource::seek)
      .method("update", &PhVideoTextureResource::update)
      .method("prepareGpuResources",
              &PhVideoTextureResource::prepareGpuResources);
}
