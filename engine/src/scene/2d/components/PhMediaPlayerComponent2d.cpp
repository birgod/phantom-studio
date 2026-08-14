#include "PhMediaPlayerComponent2d.hpp"
#include "PhComponentRules.hpp"
#include "PhImage.hpp"
#include "PhImageTextureResource.hpp"
#include "PhMediaPlayer.hpp"
#include "PhMediaSourceResource.hpp"
#include "PhReflection.hpp"

struct PhMediaPlayerComponent2d::Impl {
  PhMediaPlayer player; // owned playback core
  bool playOnStart = true;
  bool flipH = false;
  bool flipV = false;
  std::shared_ptr<PhImageTextureResource> frameTexture =
      std::make_shared<PhImageTextureResource>();
  std::shared_ptr<const PhImage> lastFrame; // last frame pushed to the texture
  uint64_t lastFrameCount = 0;              // which one, by the playhead's count
};

PhMediaPlayerComponent2d::PhMediaPlayerComponent2d()
    : _impl(std::make_unique<Impl>()) {
  // Frames go straight into a texture, so a codec that already stores GPU
  // blocks (HAP) should not have them expanded on the way.
  _impl->player.setAcceptCompressedVideo(true);
}

PhMediaPlayerComponent2d::~PhMediaPlayerComponent2d() = default;

void PhMediaPlayerComponent2d::setSource(
    PhSharedRef<PhMediaSourceResource> source) {
  if (_impl->player.getSource().shared() == source.shared())
    return;
  _impl->player.setSource(source);
  notifyPropertyChanged("source");
}

PhSharedRef<PhMediaSourceResource> PhMediaPlayerComponent2d::getSource() const {
  return _impl->player.getSource();
}

PhMediaPlayer &PhMediaPlayerComponent2d::player() { return _impl->player; }
const PhMediaPlayer &PhMediaPlayerComponent2d::player() const {
  return _impl->player;
}

void PhMediaPlayerComponent2d::setLoop(bool loop) {
  if (_impl->player.loop() == loop)
    return;
  _impl->player.setLoop(loop);
  notifyPropertyChanged("loop");
}
bool PhMediaPlayerComponent2d::getLoop() const { return _impl->player.loop(); }

void PhMediaPlayerComponent2d::setVolume(float volume) {
  if (_impl->player.volume() == volume)
    return;
  _impl->player.setVolume(volume);
  notifyPropertyChanged("volume");
}
float PhMediaPlayerComponent2d::getVolume() const {
  return _impl->player.volume();
}

void PhMediaPlayerComponent2d::setMute(bool mute) {
  if (_impl->player.mute() == mute)
    return;
  _impl->player.setMute(mute);
  notifyPropertyChanged("mute");
}
bool PhMediaPlayerComponent2d::getMute() const { return _impl->player.mute(); }

void PhMediaPlayerComponent2d::setPlaying(bool playing) {
  _impl->player.setPlaying(playing);
  notifyPropertyChanged("playing");
}
bool PhMediaPlayerComponent2d::isPlaying() const {
  return _impl->player.isPlaying();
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

double PhMediaPlayerComponent2d::duration() const {
  return _impl->player.duration();
}

void PhMediaPlayerComponent2d::play() { _impl->player.play(); }
void PhMediaPlayerComponent2d::pause() { _impl->player.pause(); }
void PhMediaPlayerComponent2d::stop() { _impl->player.stop(); }
void PhMediaPlayerComponent2d::seek(double seconds) {
  _impl->player.seek(seconds);
}

void PhMediaPlayerComponent2d::setFlipHorizontal(bool flip) {
  if (_impl->flipH == flip)
    return;
  _impl->flipH = flip;
  notifyPropertyChanged("flipHorizontal");
}
void PhMediaPlayerComponent2d::setFlipVertical(bool flip) {
  if (_impl->flipV == flip)
    return;
  _impl->flipV = flip;
  notifyPropertyChanged("flipVertical");
}

PhTextureResource *PhMediaPlayerComponent2d::texture() const {
  return _impl->frameTexture.get();
}

PhTransport *PhMediaPlayerComponent2d::transport() { return &_impl->player; }
bool PhMediaPlayerComponent2d::flipHorizontal() const { return _impl->flipH; }
bool PhMediaPlayerComponent2d::flipVertical() const { return _impl->flipV; }

void PhMediaPlayerComponent2d::updateTextures() {
  // Acquire first: taking the frame is what advances the playhead.
  const PhVideoFrame frame = _impl->player.acquireFrame();
  const uint64_t count = _impl->player.frameCount();
  if (count != _impl->lastFrameCount) {
    if (frame.isValid() && frame.image) {
      _impl->frameTexture->pushImage(frame.image);
      _impl->lastFrame = frame.image;
      _impl->lastFrameCount = count;
    }
  }
  _impl->frameTexture->update();
}

void PhMediaPlayerComponent2d::onLoad() { _impl->player.open(); }
void PhMediaPlayerComponent2d::onUnload() { _impl->player.close(); }

void PhMediaPlayerComponent2d::onStart() {
  if (_impl->playOnStart)
    _impl->player.play();
}

void PhMediaPlayerComponent2d::onStop() { _impl->player.stop(); }

PH_REGISTRATION {
  PhType<PhMediaPlayerComponent2d>("MediaPlayerComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Media Player")
      .type_meta(PhMeta::PresetCategory, "2D")
      .type_meta(PhMeta::PresetCompanions, "RendererComponent2d")
      .type_meta(PhMeta::ExclusiveRoles,
                 phExclusiveRoles(PhTextureProvider2d::Role))
      .property("source", &PhMediaPlayerComponent2d::getSource,
                &PhMediaPlayerComponent2d::setSource)
      .property("loop", &PhMediaPlayerComponent2d::getLoop,
                &PhMediaPlayerComponent2d::setLoop)
      .property("volume", &PhMediaPlayerComponent2d::getVolume,
                &PhMediaPlayerComponent2d::setVolume)
      .property("mute", &PhMediaPlayerComponent2d::getMute,
                &PhMediaPlayerComponent2d::setMute)
      .property("playing", &PhMediaPlayerComponent2d::isPlaying,
                &PhMediaPlayerComponent2d::setPlaying)
      .meta(PhMeta::Transient, true)
      .property("playOnStart", &PhMediaPlayerComponent2d::getPlayOnStart,
                &PhMediaPlayerComponent2d::setPlayOnStart)
      .property(
          "flipHorizontal",
          [](const PhMediaPlayerComponent2d &m) { return m.flipHorizontal(); },
          [](PhMediaPlayerComponent2d &m, bool v) { m.setFlipHorizontal(v); })
      .property(
          "flipVertical",
          [](const PhMediaPlayerComponent2d &m) { return m.flipVertical(); },
          [](PhMediaPlayerComponent2d &m, bool v) { m.setFlipVertical(v); })
      .readonly_property("duration", &PhMediaPlayerComponent2d::duration)
      .method("play", &PhMediaPlayerComponent2d::play)
      .method("pause", &PhMediaPlayerComponent2d::pause)
      .method("stop", &PhMediaPlayerComponent2d::stop)
      .method("seek", &PhMediaPlayerComponent2d::seek);
}
