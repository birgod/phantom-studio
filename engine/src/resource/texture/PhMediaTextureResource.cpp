#include "resource/texture/PhMediaTextureResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPaceRegistration.hpp"
#include "media/PhMediaPlayback.hpp"
#include "reflection/PhReflection.hpp"
#include "video/PhVideoFrame.hpp"

struct PhMediaTextureResource::Impl {
  PhMediaPlayback playback;

  std::shared_ptr<const PhImage> uploaded; // last frame put on the GPU
  uint64_t uploadedCount = 0;              // which one, by the source's count

  // acquireImage() promises pixels, but a frame is uploaded as the decoder
  // produced it: blocks for HAP, YUV for most other codecs. Expanded on demand
  // and kept until the frame changes, so a CPU consumer pays once per frame
  // and everyone else pays nothing.
  //
  // Keyed by the frame count, not by the image address: the decoder pools its
  // buffers, so a later frame can arrive at the address an earlier one had and
  // a pointer key would hand back the wrong picture.
  std::shared_ptr<PhImage> decompressed;
  uint64_t decompressedCount = 0;
  bool hasDecompressed = false;
};

PhMediaTextureResource::PhMediaTextureResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge),
      _impl(std::make_unique<Impl>()) {}

PhMediaTextureResource::~PhMediaTextureResource() = default;

void PhMediaTextureResource::setSource(PhRef<PhResource> source) {
  if (!_impl->playback.setSource(std::move(source)))
    return;
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  _impl->hasDecompressed = false;
  notifyPropertyChanged("source");
}

PhRef<PhResource> PhMediaTextureResource::source() const {
  return _impl->playback.source();
}

void PhMediaTextureResource::setSensor(const std::string &name) {
  if (!_impl->playback.setSensor(name))
    return;
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  _impl->hasDecompressed = false;
  notifyPropertyChanged("sensor");
}

const std::string &PhMediaTextureResource::sensor() const {
  return _impl->playback.sensor();
}

std::string PhMediaTextureResource::sourceOptions() const {
  return PhMediaPlayback::sourceOptions();
}

std::string PhMediaTextureResource::sensorOptions() const {
  return _impl->playback.sensorOptions();
}

bool PhMediaTextureResource::hasDeviceSource() const {
  return _impl->playback.isDeviceSource();
}

void PhMediaTextureResource::setLoop(bool loop) {
  if (_impl->playback.setLoop(loop))
    notifyPropertyChanged("loop");
}
bool PhMediaTextureResource::loop() const { return _impl->playback.loop(); }

void PhMediaTextureResource::setAutoPlay(bool autoPlay) {
  if (_impl->playback.setAutoPlay(autoPlay))
    notifyPropertyChanged("autoPlay");
}
bool PhMediaTextureResource::autoPlay() const {
  return _impl->playback.autoPlay();
}

void PhMediaTextureResource::onPaceChanged(const PhPlayPace &pace,
                                           const char *property) {
  _impl->playback.setPace(pace);
  notifyPropertyChanged(property);
}

const PhTransport *PhMediaTextureResource::pacedPlayer() const {
  return _impl->playback.transport();
}

void PhMediaTextureResource::setVolume(float volume) {
  if (_impl->playback.setVolume(volume))
    notifyPropertyChanged("volume");
}
float PhMediaTextureResource::volume() const {
  return _impl->playback.volume();
}

void PhMediaTextureResource::setAudioBus(const std::string &bus) {
  if (_impl->playback.setAudioBus(bus))
    notifyPropertyChanged("audioBus");
}
const std::string &PhMediaTextureResource::audioBus() const {
  return _impl->playback.audioBus();
}

void PhMediaTextureResource::setMute(bool mute) {
  if (_impl->playback.setMute(mute))
    notifyPropertyChanged("mute");
}
bool PhMediaTextureResource::mute() const { return _impl->playback.mute(); }

void PhMediaTextureResource::setPlaying(bool playing) {
  _impl->playback.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhMediaTextureResource::isPlaying() const {
  return _impl->playback.isPlaying();
}
double PhMediaTextureResource::duration() const {
  return _impl->playback.duration();
}

void PhMediaTextureResource::play() { _impl->playback.play(); }
void PhMediaTextureResource::pause() { _impl->playback.pause(); }
void PhMediaTextureResource::stop() { _impl->playback.stop(); }
void PhMediaTextureResource::seek(double seconds) {
  _impl->playback.seek(seconds);
}

PhTransport *PhMediaTextureResource::transport() {
  return _impl->playback.transport();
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
  if (!_impl->uploaded || !PhImageOps::needsExpansion(*_impl->uploaded))
    return _impl->uploaded;

  if (!_impl->hasDecompressed ||
      _impl->decompressedCount != _impl->uploadedCount) {
    auto decoded = PhImageOps::convert(*_impl->uploaded, PhPixelFormat::RGBA8);
    if (!decoded)
      return nullptr;
    _impl->decompressed = std::move(decoded);
    _impl->decompressedCount = _impl->uploadedCount;
    _impl->hasDecompressed = true;
  }
  return _impl->decompressed;
}

void PhMediaTextureResource::update() {
  const PhVideoFrame frame = _impl->playback.acquire();
  const uint64_t count = _impl->playback.frameCount();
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
  _impl->playback.setActive(true);
  PhTextureResource::onEnable();
}

void PhMediaTextureResource::onDisable() {
  _impl->playback.setActive(false);
  _impl->uploaded.reset();
  _impl->uploadedCount = 0;
  _impl->decompressed.reset();
  _impl->hasDecompressed = false;
  PhTextureResource::onDisable();
}

PH_REGISTRATION {
  PhType<PhMediaTextureResource> type("MediaTextureResource");
  type.module("Resource")
      .constructor<>()
      .base<PhTextureResource>()
      .method("sourceOptions", &PhMediaTextureResource::sourceOptions)
      .meta(PhMeta::ReadOnly)
      .method("sensorOptions", &PhMediaTextureResource::sensorOptions)
      .meta(PhMeta::ReadOnly)
      .property("source", &PhMediaTextureResource::source,
                &PhMediaTextureResource::setSource)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::OptionsMethod, "sourceOptions")
      .meta(PhMeta::Description,
            "What to show: a movie, a stream, a capture card, or a device "
            "with a picture (a webcam, a depth camera).")
      .readOnlyProperty("hasDeviceSource",
                        &PhMediaTextureResource::hasDeviceSource)
      .meta(PhMeta::EditorVisible, false)
      .property("sensor", &PhMediaTextureResource::sensor,
                &PhMediaTextureResource::setSensor)
      .meta(PhMeta::OptionsMethod, "sensorOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasDeviceSource")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      .property("loop", &PhMediaTextureResource::loop,
                &PhMediaTextureResource::setLoop);
  phRegisterPace(type);
  type.property("autoPlay", &PhMediaTextureResource::autoPlay,
                &PhMediaTextureResource::setAutoPlay)
      .property("volume", &PhMediaTextureResource::volume,
                &PhMediaTextureResource::setVolume)
      .property("mute", &PhMediaTextureResource::mute,
                &PhMediaTextureResource::setMute)
      .property("audioBus", &PhMediaTextureResource::audioBus,
                &PhMediaTextureResource::setAudioBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix the sound is heard on. Empty is the master mix.")
      .property("playing", &PhMediaTextureResource::isPlaying,
                &PhMediaTextureResource::setPlaying)
      .meta(PhMeta::Transient) // runtime state, not persisted
      .readOnlyProperty("duration", &PhMediaTextureResource::duration)
      .method("play", &PhMediaTextureResource::play)
      .method("pause", &PhMediaTextureResource::pause)
      .method("stop", &PhMediaTextureResource::stop)
      .method("seek", &PhMediaTextureResource::seek)
      .method("update", &PhMediaTextureResource::update)
      .method("prepareGpuResources",
              &PhMediaTextureResource::prepareGpuResources);
}
