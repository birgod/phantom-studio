#include "scene/composite/components/PhMediaPlayerLayerComponent.hpp"

#include "core/PhImage.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhPlayPaceRegistration.hpp"
#include "media/PhMediaPlayback.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhTextureCrop2d.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhSceneMeta.hpp"
#include "video/PhVideoFrame.hpp"

struct PhMediaPlayerLayerComponent::Impl {
  PhMediaPlayback playback;
  bool playOnStart = true;
  bool flipH = false;
  bool flipV = false;
  PhTextureCrop2d crop;
  std::shared_ptr<PhImageTextureResource> frameTexture =
      std::make_shared<PhImageTextureResource>(PhTextureWrap::ClampToEdge);
  std::shared_ptr<const PhImage> lastFrame; // last frame pushed to the texture
  uint64_t lastFrameCount = 0;              // which one, by the source's count
};

PhMediaPlayerLayerComponent::PhMediaPlayerLayerComponent()
    : _impl(std::make_unique<Impl>()) {}

PhMediaPlayerLayerComponent::~PhMediaPlayerLayerComponent() = default;

void PhMediaPlayerLayerComponent::setSource(PhRef<PhResource> source) {
  if (_impl->playback.setSource(std::move(source)))
    notifyPropertyChanged("source");
}

PhRef<PhResource> PhMediaPlayerLayerComponent::source() const {
  return _impl->playback.source();
}

void PhMediaPlayerLayerComponent::setSensor(const std::string &name) {
  if (_impl->playback.setSensor(name))
    notifyPropertyChanged("sensor");
}

const std::string &PhMediaPlayerLayerComponent::sensor() const {
  return _impl->playback.sensor();
}

std::string PhMediaPlayerLayerComponent::sourceOptions() const {
  return PhMediaPlayback::sourceOptions();
}

std::string PhMediaPlayerLayerComponent::sensorOptions() const {
  return _impl->playback.sensorOptions();
}

bool PhMediaPlayerLayerComponent::hasDeviceSource() const {
  return _impl->playback.isDeviceSource();
}

void PhMediaPlayerLayerComponent::setLoop(bool loop) {
  if (_impl->playback.setLoop(loop))
    notifyPropertyChanged("loop");
}
bool PhMediaPlayerLayerComponent::loop() const {
  return _impl->playback.loop();
}

void PhMediaPlayerLayerComponent::onPaceChanged(const PhPlayPace &pace,
                                                const char *property) {
  _impl->playback.setPace(pace);
  notifyPropertyChanged(property);
}

const PhTransport *PhMediaPlayerLayerComponent::pacedPlayer() const {
  return _impl->playback.transport();
}

void PhMediaPlayerLayerComponent::setVolume(float volume) {
  if (_impl->playback.setVolume(volume))
    notifyPropertyChanged("volume");
}
float PhMediaPlayerLayerComponent::volume() const {
  return _impl->playback.volume();
}

void PhMediaPlayerLayerComponent::setAudioBus(const std::string &bus) {
  if (_impl->playback.setAudioBus(bus))
    notifyPropertyChanged("audioBus");
}
const std::string &PhMediaPlayerLayerComponent::audioBus() const {
  return _impl->playback.audioBus();
}

void PhMediaPlayerLayerComponent::setMute(bool mute) {
  if (_impl->playback.setMute(mute))
    notifyPropertyChanged("mute");
}
bool PhMediaPlayerLayerComponent::mute() const {
  return _impl->playback.mute();
}

void PhMediaPlayerLayerComponent::setPlaying(bool playing) {
  if (_impl->playback.setPlaying(playing))
    notifyPropertyChanged("playing");
}
bool PhMediaPlayerLayerComponent::isPlaying() const {
  return _impl->playback.requestedPlaying();
}

void PhMediaPlayerLayerComponent::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}
bool PhMediaPlayerLayerComponent::playOnStart() const {
  return _impl->playOnStart;
}

double PhMediaPlayerLayerComponent::duration() const {
  return _impl->playback.duration();
}

bool PhMediaPlayerLayerComponent::hasPositionedSource() const {
  return _impl->playback.isPositioned();
}

void PhMediaPlayerLayerComponent::play() { _impl->playback.play(); }
void PhMediaPlayerLayerComponent::pause() { _impl->playback.pause(); }
void PhMediaPlayerLayerComponent::stop() { _impl->playback.stop(); }
void PhMediaPlayerLayerComponent::seek(double seconds) {
  _impl->playback.seek(seconds);
}

void PhMediaPlayerLayerComponent::setFlipHorizontal(bool flip) {
  if (_impl->flipH == flip)
    return;
  _impl->flipH = flip;
  notifyPropertyChanged("flipHorizontal");
}
void PhMediaPlayerLayerComponent::setFlipVertical(bool flip) {
  if (_impl->flipV == flip)
    return;
  _impl->flipV = flip;
  notifyPropertyChanged("flipVertical");
}

PhTextureCrop2d PhMediaPlayerLayerComponent::crop() const {
  return _impl->crop;
}

void PhMediaPlayerLayerComponent::setCrop(const PhTextureCrop2d &crop) {
  const PhTextureCrop2d was = _impl->crop;
  _impl->crop = crop.normalized();
  if (_impl->crop == was)
    return;
  notifyPropertyChanged("crop");
  if (_impl->crop.left != was.left)
    notifyPropertyChanged("cropLeft");
  if (_impl->crop.top != was.top)
    notifyPropertyChanged("cropTop");
  if (_impl->crop.right != was.right)
    notifyPropertyChanged("cropRight");
  if (_impl->crop.bottom != was.bottom)
    notifyPropertyChanged("cropBottom");
}

#define PH_MEDIA_CROP_ACCESSORS(Name, member, opposite, property)              \
  float PhMediaPlayerLayerComponent::crop##Name() const {                      \
    return _impl->crop.member;                                                 \
  }                                                                            \
  void PhMediaPlayerLayerComponent::setCrop##Name(float crop) {                \
    if (!PhTextureCrop2d::setEdge(_impl->crop.member, _impl->crop.opposite,    \
                                  crop))                                       \
      return;                                                                  \
    notifyPropertyChanged("crop");                                             \
    notifyPropertyChanged(property);                                           \
  }

PH_MEDIA_CROP_ACCESSORS(Left, left, right, "cropLeft")
PH_MEDIA_CROP_ACCESSORS(Top, top, bottom, "cropTop")
PH_MEDIA_CROP_ACCESSORS(Right, right, left, "cropRight")
PH_MEDIA_CROP_ACCESSORS(Bottom, bottom, top, "cropBottom")

#undef PH_MEDIA_CROP_ACCESSORS

PhTextureResource *PhMediaPlayerLayerComponent::providedTexture() const {
  return _impl->frameTexture.get();
}

PhRectf PhMediaPlayerLayerComponent::sourceRect() const {
  return _impl->crop.sourceRect();
}

PhTransport *PhMediaPlayerLayerComponent::transport() {
  return _impl->playback.transport();
}
bool PhMediaPlayerLayerComponent::flipHorizontal() const {
  return _impl->flipH;
}
bool PhMediaPlayerLayerComponent::flipVertical() const { return _impl->flipV; }

bool PhMediaPlayerLayerComponent::hasLiveContent() const {
  return _impl->playback.source() && !_impl->playback.isPositioned();
}

void PhMediaPlayerLayerComponent::onUpdateContent() {
  // Acquire first, then compare (see PhMediaPlayback::acquire).
  const PhVideoFrame frame = _impl->playback.acquire();
  const uint64_t count = _impl->playback.frameCount();
  if (count != _impl->lastFrameCount) {
    if (frame.isValid() && frame.image) {
      _impl->frameTexture->pushImage(frame.image);
      _impl->lastFrame = frame.image;
      _impl->lastFrameCount = count;
    }
  }
  _impl->frameTexture->update();
}

// Paused while unseen rather than closed: reopening a movie is not free, and a
// switcher that brings it back expects the picture at once.
void PhMediaPlayerLayerComponent::onActiveInHierarchyChanged(bool active) {
  _impl->playback.setSuspended(!active);
}

void PhMediaPlayerLayerComponent::onRewind() { _impl->playback.seek(0.0); }

void PhMediaPlayerLayerComponent::onLoad() { _impl->playback.setActive(true); }
void PhMediaPlayerLayerComponent::onUnload() {
  _impl->playback.setActive(false);
}

void PhMediaPlayerLayerComponent::onStart() {
  if (_impl->playOnStart)
    _impl->playback.play();
}

void PhMediaPlayerLayerComponent::onStop() { _impl->playback.stop(); }

PH_REGISTRATION {
  PhType<PhMediaPlayerLayerComponent> type("MediaPlayerLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Media Player")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .method("sourceOptions", &PhMediaPlayerLayerComponent::sourceOptions)
      .meta(PhMeta::ReadOnly)
      .method("sensorOptions", &PhMediaPlayerLayerComponent::sensorOptions)
      .meta(PhMeta::ReadOnly)
      .property("source", &PhMediaPlayerLayerComponent::source,
                &PhMediaPlayerLayerComponent::setSource)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::OptionsMethod, "sourceOptions")
      .meta(PhMeta::Description,
            "What to show: a movie, a stream, a capture card, or a device "
            "with a picture (a webcam, a depth camera).")
      .readOnlyProperty("hasDeviceSource",
                        &PhMediaPlayerLayerComponent::hasDeviceSource)
      .meta(PhMeta::EditorVisible, false)
      .property("sensor", &PhMediaPlayerLayerComponent::sensor,
                &PhMediaPlayerLayerComponent::setSensor)
      .meta(PhMeta::OptionsMethod, "sensorOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasDeviceSource")
      .meta(PhMeta::Description,
            "Which of the device's sensors. Empty is the first with a "
            "picture.")
      // What EditorVisibleWhen below asks. Not a row of its own -- it says
      // something about the source, which already has one.
      .readOnlyProperty("hasPositionedSource",
                        &PhMediaPlayerLayerComponent::hasPositionedSource)
      .meta(PhMeta::EditorVisible, false)
      .property("loop", &PhMediaPlayerLayerComponent::loop,
                &PhMediaPlayerLayerComponent::setLoop)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource");
  phRegisterPace(type, "hasPositionedSource");
  type.property("volume", &PhMediaPlayerLayerComponent::volume,
                &PhMediaPlayerLayerComponent::setVolume)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("mute", &PhMediaPlayerLayerComponent::mute,
                &PhMediaPlayerLayerComponent::setMute)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("audioBus", &PhMediaPlayerLayerComponent::audioBus,
                &PhMediaPlayerLayerComponent::setAudioBus)
      .meta(PhMeta::Widget, "audioBus")
      .meta(PhMeta::Description,
            "The mix the sound is heard on. Empty is the master mix.")
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("playing", &PhMediaPlayerLayerComponent::isPlaying,
                &PhMediaPlayerLayerComponent::setPlaying)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("playOnStart", &PhMediaPlayerLayerComponent::playOnStart,
                &PhMediaPlayerLayerComponent::setPlayOnStart)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .property("flipHorizontal", &PhMediaPlayerLayerComponent::flipHorizontal,
                &PhMediaPlayerLayerComponent::setFlipHorizontal)
      .property("flipVertical", &PhMediaPlayerLayerComponent::flipVertical,
                &PhMediaPlayerLayerComponent::setFlipVertical)
      .property("crop", &PhMediaPlayerLayerComponent::crop,
                &PhMediaPlayerLayerComponent::setCrop)
      .meta(PhMeta::EditorVisible, false)
      .property("cropLeft", &PhMediaPlayerLayerComponent::cropLeft,
                &PhMediaPlayerLayerComponent::setCropLeft)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropTop", &PhMediaPlayerLayerComponent::cropTop,
                &PhMediaPlayerLayerComponent::setCropTop)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropRight", &PhMediaPlayerLayerComponent::cropRight,
                &PhMediaPlayerLayerComponent::setCropRight)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .property("cropBottom", &PhMediaPlayerLayerComponent::cropBottom,
                &PhMediaPlayerLayerComponent::setCropBottom)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 1)
      .meta(PhMeta::Widget, "slider")
      .readOnlyProperty("duration", &PhMediaPlayerLayerComponent::duration)
      .meta(PhMeta::EditorVisibleWhen, "hasPositionedSource")
      .method("play", &PhMediaPlayerLayerComponent::play)
      .method("pause", &PhMediaPlayerLayerComponent::pause)
      .method("stop", &PhMediaPlayerLayerComponent::stop)
      .method("seek", &PhMediaPlayerLayerComponent::seek);
}
