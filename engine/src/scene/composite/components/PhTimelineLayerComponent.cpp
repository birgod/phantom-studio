#include "scene/composite/components/PhTimelineLayerComponent.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/animation/PhTimelineResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhTimecodeChase.hpp"
#include "scene/PhTimelineRecording.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>

PhTimelineLayerComponent::PhTimelineLayerComponent() {
  setName("Timeline");
  PhTimelineTrial::setWrite(_player, *this);
}

PhTimelineLayerComponent::~PhTimelineLayerComponent() = default;

PhScene *PhTimelineLayerComponent::scene() const {
  PhLayer *node = layer();
  return node ? node->scene() : nullptr;
}

PhRef<PhTimelineResource> PhTimelineLayerComponent::timelineResource() const {
  return _timelineRef.shared();
}

void PhTimelineLayerComponent::setTimelineResource(
    PhRef<PhTimelineResource> resource) {
  if (_timelineRef.shared() == resource.shared())
    return;
  _timelineRef = resource.shared();
  syncTimelineOverride();
  notifyPropertyChanged("timelineResource");
}

void PhTimelineLayerComponent::syncTimelineOverride() {
  if (auto *resource = _timelineRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setTimelineOverride(resource->timeline());
  } else {
    _player.setTimelineOverride(nullptr);
  }
}

PhRef<PhSensorSourceResource> PhTimelineLayerComponent::chaseDevice() const {
  return _chaseDevice.shared();
}

void PhTimelineLayerComponent::setChaseDevice(
    PhRef<PhSensorSourceResource> device) {
  if (_chaseDevice.shared() == device.shared())
    return;
  _chaseDevice = device.shared();
  applyChase();
  notifyPropertyChanged("chaseDevice");
}

void PhTimelineLayerComponent::setChaseOffset(const std::string &offset) {
  if (_chaseOffset == offset)
    return;
  _chaseOffset = offset;
  notifyPropertyChanged("chaseOffset");
}

void PhTimelineLayerComponent::setChaseTolerance(double seconds) {
  seconds = std::clamp(seconds, 0.001, 10.0);
  if (_chaseTolerance == seconds)
    return;
  _chaseTolerance = seconds;
  applyChase();
  notifyPropertyChanged("chaseTolerance");
}

void PhTimelineLayerComponent::setFollowsMusic(bool follows) {
  if (_followsMusic == follows)
    return;
  _followsMusic = follows;
  applyMusic();
  notifyPropertyChanged("followsMusic");
}

void PhTimelineLayerComponent::applyMusic() {
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!_followsMusic || !audio) {
    _player.setMusicCount(nullptr);
    return;
  }
  _player.setMusicCount(
      [audio](double time) { return audio->music().counted(time); });
}

void PhTimelineLayerComponent::applyChase() {
  if (!_chaseDevice.get()) {
    _player.setChase(nullptr);
    return;
  }
  // The component owns the player, so it outlives the call.
  _player.setChase(
      [this] { return phTimecodeChase(_chaseDevice.get(), _chaseOffset); },
      _chaseTolerance);
}

std::string PhTimelineLayerComponent::lastMarker() const {
  return _player.lastMarker();
}

void PhTimelineLayerComponent::evaluateNow() {
  syncTimelineOverride();
  if (auto *s = scene())
    PhTimelineTrial::show(*this, *s, _player);
}

void PhTimelineLayerComponent::onLoad() {
  PhLayerComponent::onLoad();
  PhTimelineTrial::setClock(_player);
}

void PhTimelineLayerComponent::onUnload() {
  if (!isStarted()) {
    if (_player.isPlaying())
      _player.stop();
    _trial.end(*this, scene(), _player);
  }
  PhLayerComponent::onUnload();
}

bool PhTimelineLayerComponent::hasLiveContent() const {
  return !isStarted() && _player.isPlaying();
}

void PhTimelineLayerComponent::onUpdateContent() {
  PhLayerComponent::onUpdateContent();
  if (isStarted() || !scene())
    return;
  syncTimelineOverride();
  _trial.step(*this, *scene(), _player);
}

void PhTimelineLayerComponent::onEnabledChanged(bool enabled) {
  if (!enabled && !isStarted())
    _trial.end(*this, scene(), _player);
}

void PhTimelineLayerComponent::onStart() {
  syncTimelineOverride();
  // From where it is, as it is set to: not because it was being tried.
  _trial.end(*this, scene(), _player);
  PhTimelineTrial::setClock(_player);
  PhTimelineTrial::setMusic(_player);
  applyMusic();
  applyChase();
  // One that another timeline plays does nothing until that one says so.
  if (!_player.chasing() && PhTimelinePlayer::isConducted(scene(), _player))
    _player.rest();
  else if (_autoPlay && !_player.chasing())
    _player.playWithScene();
}

void PhTimelineLayerComponent::onStop() {
  _player.stop();
  setRecording(false);
}

void PhTimelineLayerComponent::setRecording(bool recording) {
  if (_player.recording() == recording)
    return;
  _player.setRecording(recording);
  phKeepRecorded(*this, scene(), _player);
  notifyPropertyChanged("recording");
}

void PhTimelineLayerComponent::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  // An edit of the asset makes another timeline of it.
  syncTimelineOverride();
  _player.advance(deltaTime);
  _player.evaluate(s);
  if (!_player.isPlaying())
    phKeepRecorded(*this, s, _player);
}

PH_REGISTRATION {
  PhType<PhTimelineLayerComponent>("TimelineLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Timeline")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .property("timelineResource", &PhTimelineLayerComponent::timelineResource,
                &PhTimelineLayerComponent::setTimelineResource)
      .meta(PhMeta::Label, "Timeline Asset")
      .meta(PhMeta::NewAsset, "TimelineResource")
      .meta(PhMeta::Description,
            "A timeline shared as an asset, played instead of its own.")
      .property("timeline", &PhTimelineLayerComponent::timeline,
                &PhTimelineLayerComponent::setTimeline)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Its tracks, clips and keys, edited in the Timeline panel.")
      .property("autoPlay", &PhTimelineLayerComponent::autoPlay,
                &PhTimelineLayerComponent::setAutoPlay)
      .property("loop", &PhTimelineLayerComponent::loop,
                &PhTimelineLayerComponent::setLoop)
      .property("speed", &PhTimelineLayerComponent::speed,
                &PhTimelineLayerComponent::setSpeed)
      .property("followsMusic", &PhTimelineLayerComponent::followsMusic,
                &PhTimelineLayerComponent::setFollowsMusic)
      .meta(PhMeta::Description,
            "Go as fast as the music: at the tempo the timeline is arranged "
            "to it goes at its speed. One without a tempo does not follow, "
            "nor while it follows a timecode.")
      .readOnlyProperty("playing", &PhTimelineLayerComponent::playing)
      .property("chaseDevice", &PhTimelineLayerComponent::chaseDevice,
                &PhTimelineLayerComponent::setChaseDevice)
      .meta(PhMeta::Description,
            "A timecode device to follow (an LTC Reader): the timeline plays, "
            "parks and locates with its code instead of its own play and "
            "stop.")
      .property("chaseOffset", &PhTimelineLayerComponent::chaseOffset,
                &PhTimelineLayerComponent::setChaseOffset)
      .meta(PhMeta::Description,
            "The timecode at the timeline's beginning, \"01:00:00:00\".")
      .property("chaseTolerance", &PhTimelineLayerComponent::chaseTolerance,
                &PhTimelineLayerComponent::setChaseTolerance)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds the timeline may be off the code before it is put back "
            "where the code is.")
      .readOnlyProperty("chaseStatus", &PhTimelineLayerComponent::chaseStatus)
      .meta(PhMeta::Transient)
      .readOnlyProperty("lastMarker", &PhTimelineLayerComponent::lastMarker)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The last marker the playhead played through.")
      .readOnlyProperty("markerCount", &PhTimelineLayerComponent::markerCount)
      .meta(PhMeta::Transient)
      .property("recording", &PhTimelineLayerComponent::recording,
                &PhTimelineLayerComponent::setRecording)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Make keys of what is done to the properties of its recording "
            "tracks while it plays.")
      .method("play", &PhTimelineLayerComponent::play)
      .meta(PhMeta::Description,
            "Works while the scene is stopped, to try it: what it "
            "animates is back when it is stopped.")
      .method("pause", &PhTimelineLayerComponent::pause)
      .method("stop", &PhTimelineLayerComponent::stop)
      .method("cue", &PhTimelineLayerComponent::cue)
      .params({"time"});
}
