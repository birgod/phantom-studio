#include "PhMediaTextureResource.hpp"
#include "PhAssetServer.hpp"
#include "PhBlockCompression.hpp"
#include "PhImage.hpp"
#include "PhMediaResource.hpp"
#include "PhMediaSource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTransport.hpp"
#include "PhTypeRegistry.hpp"

struct PhMediaTextureResource::Impl {
  PhResourceRef<PhMediaResource> source;
  std::shared_ptr<PhMediaSource> opened;

  // Authored transport. The source comes and goes with enable / disable, so
  // these are the values, not a cache of the source's.
  bool loop = false;
  bool autoPlay = false;
  float volume = 1.0f;
  bool mute = false;

  std::shared_ptr<const PhImage> uploaded; // last frame put on the GPU
  uint64_t uploadedCount = 0;              // which one, by the source's count

  // acquireImage() promises pixels, but a HAP frame is uploaded as blocks.
  // Decompressed on demand and kept until the frame changes, so a CPU consumer
  // pays once per frame and everyone else pays nothing.
  //
  // Keyed by the frame count, not by the image address: the decoder pools its
  // buffers, so a later frame can arrive at the address an earlier one had and
  // a pointer key would hand back the wrong picture.
  std::shared_ptr<PhImage> decompressed;
  uint64_t decompressedCount = 0;
  bool hasDecompressed = false;

  PhTransport *transport() const {
    return opened ? opened->transport() : nullptr;
  }

  // We run the lifecycle of what we own, and transport() already says what we
  // own: a playhead was built for us, a capture belongs to the resource and is
  // held open by the enable claim.
  void release() {
    if (opened && !opened->isLive())
      opened->close();
    opened.reset();
  }

  void adopt(std::shared_ptr<PhMediaSource> next) {
    opened = std::move(next);
    if (!opened)
      return;
    // Frames go straight to a texture here, so a codec that already stores GPU
    // blocks (HAP) should not have them expanded on the way.
    opened->setAcceptCompressedVideo(true);

    auto *transport = opened->transport();
    if (!transport)
      return; // live: already running, and nothing to position
    transport->setLoop(loop);
    transport->setVolume(volume);
    transport->setMute(mute);
    opened->open();
    if (autoPlay)
      transport->play();
  }

  PhMediaSource *ensureSource() {
    auto *resource = source.get();
    if (!resource) {
      release();
      return nullptr;
    }
    // A live input is asked again every frame: the resource swaps its capture
    // underneath when the device or the stream name changes, and holding the
    // old one would keep showing a camera nobody selected any more. A playhead
    // is ours and is never rebuilt behind our back.
    if (!opened || opened->isLive()) {
      auto next = resource->openSource();
      if (next != opened) {
        release();
        adopt(std::move(next));
      }
    }
    return opened.get();
  }
};

PhMediaTextureResource::PhMediaTextureResource()
    : _impl(std::make_unique<Impl>()) {}

PhMediaTextureResource::~PhMediaTextureResource() { _impl->release(); }

void PhMediaTextureResource::setSource(PhSharedRef<PhMediaResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  _impl->release();
  _impl->source.set(source.shared());
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  _impl->hasDecompressed = false;
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaResource> PhMediaTextureResource::getSource() const {
  return _impl->source.shared();
}

void PhMediaTextureResource::setLoop(bool loop) {
  if (_impl->loop == loop)
    return;
  _impl->loop = loop;
  if (auto *transport = _impl->transport())
    transport->setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhMediaTextureResource::getLoop() const { return _impl->loop; }

void PhMediaTextureResource::setAutoPlay(bool autoPlay) {
  if (_impl->autoPlay == autoPlay)
    return;
  _impl->autoPlay = autoPlay;
  notifyPropertyChanged("autoPlay");
}
bool PhMediaTextureResource::getAutoPlay() const { return _impl->autoPlay; }

void PhMediaTextureResource::setVolume(float volume) {
  if (_impl->volume == volume)
    return;
  _impl->volume = volume;
  if (auto *transport = _impl->transport())
    transport->setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhMediaTextureResource::getVolume() const { return _impl->volume; }

void PhMediaTextureResource::setMute(bool mute) {
  if (_impl->mute == mute)
    return;
  _impl->mute = mute;
  if (auto *transport = _impl->transport())
    transport->setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhMediaTextureResource::getMute() const { return _impl->mute; }

void PhMediaTextureResource::setPlaying(bool playing) {
  if (auto *transport = _impl->transport())
    playing ? transport->play() : transport->pause();
  notifyPropertyChanged("playing");
}
bool PhMediaTextureResource::isPlaying() const {
  auto *transport = _impl->transport();
  return transport && transport->isPlaying();
}
double PhMediaTextureResource::duration() const {
  auto *transport = _impl->transport();
  return transport ? transport->duration() : 0.0;
}

void PhMediaTextureResource::play() {
  if (auto *transport = _impl->transport())
    transport->play();
}
void PhMediaTextureResource::pause() {
  if (auto *transport = _impl->transport())
    transport->pause();
}
void PhMediaTextureResource::stop() {
  if (auto *transport = _impl->transport())
    transport->stop();
}
void PhMediaTextureResource::seek(double seconds) {
  if (auto *transport = _impl->transport())
    transport->seek(seconds);
}

bool PhMediaTextureResource::loadSource(const std::string &path) {
  // Instance-backed: `path` is this texture's .res data file. Restore the
  // serialized source reference (and any sampler settings).
  return PhAssetServer::loadInstanceData(
      this, PhTypeRegistry::getType<PhMediaTextureResource>(), path);
}

void PhMediaTextureResource::prepareGpuResources() {
  // Deliberately does not acquire: for a positioned source, taking a frame
  // advances the playhead to the clock, and this runs at a different moment in
  // the frame than update(). Two advances per displayed frame means the second
  // can consume the frame the first just uploaded -- seen as dropped frames,
  // not as speed. update() takes frames; this only re-uploads what it chose.
  if (_impl->uploaded)
    uploadImageToGpu(*_impl->uploaded);
}

std::shared_ptr<const PhImage> PhMediaTextureResource::acquireImage() const {
  if (!_impl->uploaded || !phIsBlockCompressed(_impl->uploaded->format()))
    return _impl->uploaded;

  if (!_impl->hasDecompressed ||
      _impl->decompressedCount != _impl->uploadedCount) {
    auto decoded = std::make_shared<PhImage>();
    if (!phDecompressBlockImage(*_impl->uploaded, *decoded))
      return nullptr;
    _impl->decompressed = std::move(decoded);
    _impl->decompressedCount = _impl->uploadedCount;
    _impl->hasDecompressed = true;
  }
  return _impl->decompressed;
}

void PhMediaTextureResource::update() {
  auto *source = _impl->ensureSource();
  if (!source)
    return;

  // Acquire first, then compare -- the one rule for every media source (see
  // PhMediaSource::frameCount). For a positioned source, taking the frame is
  // what advances the playhead to the one the clock has reached, so asking the
  // count first would freeze playback on whatever frame was showing.
  const PhVideoFrame frame = source->acquireFrame();
  const uint64_t count = source->frameCount();
  if (count == _impl->uploadedCount)
    return; // nothing new since the last upload

  // Pooled frames are backed by an image, which is the path that already knows
  // how to upload every format the engine has.
  if (!frame.isValid() || !frame.image)
    return;
  if (uploadImageToGpu(*frame.image)) {
    _impl->uploaded = frame.image;
    _impl->uploadedCount = count;
  }
}

void PhMediaTextureResource::onEnable() {
  _impl->source.setActive(true);
  _impl->ensureSource();
  PhTextureResource::onEnable();
}

void PhMediaTextureResource::onDisable() {
  _impl->release();
  _impl->source.setActive(false);
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  _impl->decompressed.reset();
  _impl->hasDecompressed = false;
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhMediaTextureResource>("MediaTextureResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhTextureResource>()
      .property("source", &PhMediaTextureResource::getSource,
                &PhMediaTextureResource::setSource)
      .property("loop", &PhMediaTextureResource::getLoop,
                &PhMediaTextureResource::setLoop)
      .property("autoPlay", &PhMediaTextureResource::getAutoPlay,
                &PhMediaTextureResource::setAutoPlay)
      .property("volume", &PhMediaTextureResource::getVolume,
                &PhMediaTextureResource::setVolume)
      .property("mute", &PhMediaTextureResource::getMute,
                &PhMediaTextureResource::setMute)
      .property("playing", &PhMediaTextureResource::isPlaying,
                &PhMediaTextureResource::setPlaying)
      .meta(PhMeta::Transient, true) // runtime state, not persisted
      .readonly_property("duration", &PhMediaTextureResource::duration)
      .method("play", &PhMediaTextureResource::play)
      .method("pause", &PhMediaTextureResource::pause)
      .method("stop", &PhMediaTextureResource::stop)
      .method("seek", &PhMediaTextureResource::seek)
      .method("update", &PhMediaTextureResource::update)
      .method("prepareGpuResources",
              &PhMediaTextureResource::prepareGpuResources);
}
