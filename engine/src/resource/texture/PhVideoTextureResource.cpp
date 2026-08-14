#include "PhVideoTextureResource.hpp"
#include "PhAssetServer.hpp"
#include "PhBlockCompression.hpp"
#include "PhImage.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhReflection.hpp"
#include "PhTypeRegistry.hpp"

struct PhVideoTextureResource::Impl {
  PhMediaPlayer player;              // owned playback core
  std::shared_ptr<const PhImage> uploaded; // last frame uploaded to the GPU
  uint64_t uploadedCount = 0;              // which one, by the playhead's count

  // acquireImage() promises pixels, but a HAP frame is uploaded as blocks.
  // Decompressed on demand and kept until the frame changes, so a CPU consumer
  // pays once per frame and everyone else pays nothing.
  std::shared_ptr<PhImage> decompressed;
  const PhImage *decompressedFrom = nullptr;
};

PhVideoTextureResource::PhVideoTextureResource()
    : _impl(std::make_unique<Impl>()) {
  // Frames go straight to a texture here, so a codec that already stores GPU
  // blocks (HAP) should not have them expanded on the way.
  _impl->player.setAcceptCompressedVideo(true);
}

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
  // Deliberately does not acquire: taking a frame advances the playhead to the
  // clock, and this runs at a different moment in the frame than update(). Two
  // advances per displayed frame means the second can consume the frame the
  // first just uploaded -- which is seen as dropped frames, not as speed.
  // update() owns the playhead; this only re-uploads what it chose.
  if (_impl->uploaded)
    uploadImageToGpu(*_impl->uploaded);
}

std::shared_ptr<const PhImage> PhVideoTextureResource::acquireImage() const {
  if (!_impl->uploaded || !phIsBlockCompressed(_impl->uploaded->format()))
    return _impl->uploaded;

  if (_impl->decompressedFrom != _impl->uploaded.get()) {
    auto decoded = std::make_shared<PhImage>();
    if (!phDecompressBlockImage(*_impl->uploaded, *decoded))
      return nullptr;
    _impl->decompressed = std::move(decoded);
    _impl->decompressedFrom = _impl->uploaded.get();
  }
  return _impl->decompressed;
}

void PhVideoTextureResource::update() {
  // Acquire first: taking the frame is what advances the playhead to the one
  // the clock has reached, so asking the count before acquiring would freeze
  // playback on the frame that happened to be showing.
  const PhVideoFrame frame = _impl->player.acquireFrame();
  const uint64_t count = _impl->player.frameCount();
  if (count == _impl->uploadedCount)
    return;
  if (frame.isValid() && frame.image && uploadImageToGpu(*frame.image)) {
    _impl->uploaded = frame.image;
    _impl->uploadedCount = count;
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
  PhType<PhVideoTextureResource>("VideoTextureResource")
      .module("Resource")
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
      .meta(PhMeta::Transient, true) // runtime state, not persisted
      .readonly_property("duration", &PhVideoTextureResource::duration)
      .method("play", &PhVideoTextureResource::play)
      .method("pause", &PhVideoTextureResource::pause)
      .method("stop", &PhVideoTextureResource::stop)
      .method("seek", &PhVideoTextureResource::seek)
      .method("update", &PhVideoTextureResource::update)
      .method("prepareGpuResources",
              &PhVideoTextureResource::prepareGpuResources);
}
