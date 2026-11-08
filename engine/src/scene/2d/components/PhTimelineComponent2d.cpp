#include "PhTimelineComponent2d.hpp"
#include "PhDeviceResource.hpp"
#include "PhTimecodeChase.hpp"
#include <algorithm>
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhTimelineResource.hpp"

PhTimelineComponent2d::PhTimelineComponent2d() { setName("Timeline"); }

PhTimelineComponent2d::~PhTimelineComponent2d() = default;

PhScene *PhTimelineComponent2d::scene() const {
  PhNode2d *node = getNode();
  return node ? node->getScene() : nullptr;
}

PhRef<PhTimelineResource> PhTimelineComponent2d::timelineResource() const {
  return _timelineRef.shared();
}

void PhTimelineComponent2d::setTimelineResource(
    PhRef<PhTimelineResource> resource) {
  if (_timelineRef.shared() == resource.shared())
    return;
  _timelineRef = resource.shared();
  syncTimelineOverride();
  notifyPropertyChanged("timelineResource");
}

void PhTimelineComponent2d::syncTimelineOverride() {
  if (auto *resource = _timelineRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setTimelineOverride(&resource->timeline());
  } else {
    _player.setTimelineOverride(nullptr);
  }
}

PhRef<PhDeviceResource> PhTimelineComponent2d::chaseDevice() const {
  return _chaseDevice.shared();
}

void PhTimelineComponent2d::setChaseDevice(PhRef<PhDeviceResource> device) {
  if (_chaseDevice.shared() == device.shared())
    return;
  _chaseDevice = device.shared();
  applyChase();
  notifyPropertyChanged("chaseDevice");
}

void PhTimelineComponent2d::setChaseOffset(const std::string &offset) {
  if (_chaseOffset == offset)
    return;
  _chaseOffset = offset;
  notifyPropertyChanged("chaseOffset");
}

void PhTimelineComponent2d::setChaseTolerance(double seconds) {
  seconds = std::clamp(seconds, 0.001, 10.0);
  if (_chaseTolerance == seconds)
    return;
  _chaseTolerance = seconds;
  applyChase();
  notifyPropertyChanged("chaseTolerance");
}

void PhTimelineComponent2d::applyChase() {
  if (!_chaseDevice.get()) {
    _player.setChase(nullptr);
    return;
  }
  // The component owns the player, so it outlives the call.
  _player.setChase(
      [this] { return phTimecodeChase(_chaseDevice.get(), _chaseOffset); },
      _chaseTolerance);
}

std::string PhTimelineComponent2d::lastMarker() const {
  const uint64_t count = _player.markerSequence();
  const auto markers = _player.markersSince(count > 0 ? count - 1 : 0);
  return markers.empty() ? std::string() : markers.back().name;
}

void PhTimelineComponent2d::evaluateNow() {
  if (auto *s = scene())
    _player.evaluate(s);
}

void PhTimelineComponent2d::onStart() {
  syncTimelineOverride();
  // The mix clock, so the players it starts are started on their own clock.
  if (auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>())
    _player.setClock([audio] { return audio->mixTime(); });
  applyChase();
  if (_autoPlay && !_player.chasing())
    _player.play();
}

void PhTimelineComponent2d::onStop() { _player.stop(); }

void PhTimelineComponent2d::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  _player.advance(deltaTime);
  _player.evaluate(s);
}

PH_REGISTRATION {
  PhType<PhTimelineComponent2d>("TimelineComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Timeline")
      .type_meta(PhMeta::PresetCategory, "2D")
      .property("timelineResource", &PhTimelineComponent2d::timelineResource,
                &PhTimelineComponent2d::setTimelineResource)
      .property("timeline", &PhTimelineComponent2d::getTimeline,
                &PhTimelineComponent2d::setTimeline)
      .property("autoPlay", &PhTimelineComponent2d::autoPlay,
                &PhTimelineComponent2d::setAutoPlay)
      .property("loop", &PhTimelineComponent2d::loop,
                &PhTimelineComponent2d::setLoop)
      .property("speed", &PhTimelineComponent2d::speed,
                &PhTimelineComponent2d::setSpeed)
      .readonly_property("playing", &PhTimelineComponent2d::playing)
      .property("chaseDevice", &PhTimelineComponent2d::chaseDevice,
                &PhTimelineComponent2d::setChaseDevice)
      .meta(PhMeta::Description,
            "A timecode device to follow (an LTC Reader): the timeline plays, "
            "parks and locates with its code instead of its own play and "
            "stop.")
      .property(
          "chaseOffset",
          [](const PhTimelineComponent2d &c) { return c.chaseOffset(); },
          [](PhTimelineComponent2d &c, const std::string &v) {
            c.setChaseOffset(v);
          })
      .meta(PhMeta::Description,
            "The timecode at the timeline's beginning, \"01:00:00:00\".")
      .property("chaseTolerance", &PhTimelineComponent2d::chaseTolerance,
                &PhTimelineComponent2d::setChaseTolerance)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Description,
            "Seconds the timeline may be off the code before it is put back "
            "where the code is.")
      .readonly_property("chaseStatus", &PhTimelineComponent2d::chaseStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("lastMarker", &PhTimelineComponent2d::lastMarker)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The last marker the playhead played through.")
      .readonly_property("markerCount", &PhTimelineComponent2d::markerCount)
      .meta(PhMeta::Transient, true)
      .method("play", &PhTimelineComponent2d::play)
      .method("pause", &PhTimelineComponent2d::pause)
      .method("stop", &PhTimelineComponent2d::stop)
      .method("cue", &PhTimelineComponent2d::cue)
      .params({"time"});
}
