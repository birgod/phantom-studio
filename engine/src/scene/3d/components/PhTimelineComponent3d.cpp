#include "scene/3d/components/PhTimelineComponent3d.hpp"

#include "PhEngine.hpp"
#include "asset/PhAssetMeta.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/animation/PhTimelineResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhTimecodeChase.hpp"
#include "scene/PhTimelineRecording.hpp"

#include <algorithm>

PhTimelineComponent3d::PhTimelineComponent3d() {
  setName("Timeline");
  PhTimelineTrial::setWrite(_player, *this);
}

PhTimelineComponent3d::~PhTimelineComponent3d() = default;

PhScene *PhTimelineComponent3d::scene() const {
  PhNode3d *owner = node();
  return owner ? owner->scene() : nullptr;
}

PhRef<PhTimelineResource> PhTimelineComponent3d::timelineResource() const {
  return _timelineRef.shared();
}

void PhTimelineComponent3d::setTimelineResource(
    PhRef<PhTimelineResource> resource) {
  if (_timelineRef.shared() == resource.shared())
    return;
  _timelineRef = resource.shared();
  syncTimelineOverride();
  notifyPropertyChanged("timelineResource");
}

void PhTimelineComponent3d::syncTimelineOverride() {
  if (auto *resource = _timelineRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setTimelineOverride(resource->timeline());
  } else {
    _player.setTimelineOverride(nullptr);
  }
}

PhRef<PhSensorSourceResource> PhTimelineComponent3d::chaseDevice() const {
  return _chaseDevice.shared();
}

void PhTimelineComponent3d::setChaseDevice(
    PhRef<PhSensorSourceResource> device) {
  if (_chaseDevice.shared() == device.shared())
    return;
  _chaseDevice = device.shared();
  applyChase();
  notifyPropertyChanged("chaseDevice");
}

void PhTimelineComponent3d::setChaseOffset(const std::string &offset) {
  if (_chaseOffset == offset)
    return;
  _chaseOffset = offset;
  notifyPropertyChanged("chaseOffset");
}

void PhTimelineComponent3d::setChaseTolerance(double seconds) {
  seconds = std::clamp(seconds, 0.001, 10.0);
  if (_chaseTolerance == seconds)
    return;
  _chaseTolerance = seconds;
  applyChase();
  notifyPropertyChanged("chaseTolerance");
}

void PhTimelineComponent3d::setFollowsMusic(bool follows) {
  if (_followsMusic == follows)
    return;
  _followsMusic = follows;
  applyMusic();
  notifyPropertyChanged("followsMusic");
}

void PhTimelineComponent3d::applyMusic() {
  auto *audio = PhEngine::instance().findSubsystem<PhAudioServer>();
  if (!_followsMusic || !audio) {
    _player.setMusicCount(nullptr);
    return;
  }
  _player.setMusicCount(
      [audio](double time) { return audio->music().counted(time); });
}

void PhTimelineComponent3d::applyChase() {
  if (!_chaseDevice.get()) {
    _player.setChase(nullptr);
    return;
  }
  // The component owns the player, so it outlives the call.
  _player.setChase(
      [this] { return phTimecodeChase(_chaseDevice.get(), _chaseOffset); },
      _chaseTolerance);
}

std::string PhTimelineComponent3d::lastMarker() const {
  return _player.lastMarker();
}

void PhTimelineComponent3d::evaluateNow() {
  syncTimelineOverride();
  if (auto *s = scene())
    PhTimelineTrial::show(*this, *s, _player);
}

void PhTimelineComponent3d::onLoad() {
  PhComponent3d::onLoad();
  PhTimelineTrial::setClock(_player);
}

void PhTimelineComponent3d::onUnload() {
  if (!isStarted()) {
    if (_player.isPlaying())
      _player.stop();
    _trial.end(*this, scene(), _player);
  }
  PhComponent3d::onUnload();
}

bool PhTimelineComponent3d::hasLiveContent() const {
  return !isStarted() && _player.isPlaying();
}

void PhTimelineComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  if (isStarted() || !scene())
    return;
  syncTimelineOverride();
  _trial.step(*this, *scene(), _player);
}

void PhTimelineComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled && !isStarted())
    _trial.end(*this, scene(), _player);
}

void PhTimelineComponent3d::onStart() {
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

void PhTimelineComponent3d::onStop() {
  _player.stop();
  setRecording(false);
}

void PhTimelineComponent3d::setRecording(bool recording) {
  if (_player.recording() == recording)
    return;
  _player.setRecording(recording);
  phKeepRecorded(*this, scene(), _player);
  notifyPropertyChanged("recording");
}

void PhTimelineComponent3d::onUpdate(double deltaTime) {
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
  PhType<PhTimelineComponent3d>("TimelineComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Timeline")
      .typeMeta(PhMeta::PresetCategory, "3D")
      .property("timelineResource", &PhTimelineComponent3d::timelineResource,
                &PhTimelineComponent3d::setTimelineResource)
      .meta(PhMeta::Label, "Timeline Asset")
      .meta(PhMeta::NewAsset, "TimelineResource")
      .meta(PhMeta::Description,
            "A timeline shared as an asset, played instead of its own.")
      .property("timeline", &PhTimelineComponent3d::timeline,
                &PhTimelineComponent3d::setTimeline)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "Its tracks, clips and keys, edited in the Timeline panel.")
      .property("autoPlay", &PhTimelineComponent3d::autoPlay,
                &PhTimelineComponent3d::setAutoPlay)
      .property("loop", &PhTimelineComponent3d::loop,
                &PhTimelineComponent3d::setLoop)
      .property("speed", &PhTimelineComponent3d::speed,
                &PhTimelineComponent3d::setSpeed)
      .property("followsMusic", &PhTimelineComponent3d::followsMusic,
                &PhTimelineComponent3d::setFollowsMusic)
      .meta(PhMeta::Description,
            "Go as fast as the music: at the tempo the timeline is arranged "
            "to it goes at its speed. One without a tempo does not follow, "
            "nor while it follows a timecode.")
      .readOnlyProperty("playing", &PhTimelineComponent3d::playing)
      .property("chaseDevice", &PhTimelineComponent3d::chaseDevice,
                &PhTimelineComponent3d::setChaseDevice)
      .meta(PhMeta::Description,
            "A timecode device to follow (an LTC Reader): the timeline plays, "
            "parks and locates with its code instead of its own play and "
            "stop.")
      .property("chaseOffset", &PhTimelineComponent3d::chaseOffset,
                &PhTimelineComponent3d::setChaseOffset)
      .meta(PhMeta::Description,
            "The timecode at the timeline's beginning, \"01:00:00:00\".")
      .property("chaseTolerance", &PhTimelineComponent3d::chaseTolerance,
                &PhTimelineComponent3d::setChaseTolerance)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds the timeline may be off the code before it is put back "
            "where the code is.")
      .readOnlyProperty("chaseStatus", &PhTimelineComponent3d::chaseStatus)
      .meta(PhMeta::Transient)
      .readOnlyProperty("lastMarker", &PhTimelineComponent3d::lastMarker)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The last marker the playhead played through.")
      .readOnlyProperty("markerCount", &PhTimelineComponent3d::markerCount)
      .meta(PhMeta::Transient)
      .property("recording", &PhTimelineComponent3d::recording,
                &PhTimelineComponent3d::setRecording)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Make keys of what is done to the properties of its recording "
            "tracks while it plays.")
      .method("play", &PhTimelineComponent3d::play)
      .meta(PhMeta::Description,
            "Works while the scene is stopped, to try it: what it "
            "animates is back when it is stopped.")
      .method("pause", &PhTimelineComponent3d::pause)
      .method("stop", &PhTimelineComponent3d::stop)
      .method("cue", &PhTimelineComponent3d::cue)
      .params({"time"});
}
