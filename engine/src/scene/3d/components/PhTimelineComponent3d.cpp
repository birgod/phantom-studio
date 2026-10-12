#include "PhTimelineComponent3d.hpp"
#include "PhAudioServer.hpp"
#include "PhEngine.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhTimelineResource.hpp"

PhTimelineComponent3d::PhTimelineComponent3d() { setName("Timeline"); }

PhTimelineComponent3d::~PhTimelineComponent3d() = default;

PhScene *PhTimelineComponent3d::scene() const {
  PhNode3d *node = getNode();
  return node ? node->getScene() : nullptr;
}

PhSharedRef<PhTimelineResource>
PhTimelineComponent3d::timelineResource() const {
  return _timelineRef.shared();
}

void PhTimelineComponent3d::setTimelineResource(
    PhSharedRef<PhTimelineResource> resource) {
  if (_timelineRef.shared() == resource.shared())
    return;
  _timelineRef.set(resource.shared());
  syncTimelineOverride();
  notifyPropertyChanged("timelineResource");
}

void PhTimelineComponent3d::syncTimelineOverride() {
  if (auto *resource = _timelineRef.get()) {
    if (!resource->isLoaded())
      resource->load();
    _player.setTimelineOverride(&resource->timeline());
  } else {
    _player.setTimelineOverride(nullptr);
  }
}

std::string PhTimelineComponent3d::targetId() const {
  for (const auto &b : _player.bindings())
    if (!b.objectId().empty())
      return b.objectId();
  return {};
}

void PhTimelineComponent3d::setTargetId(const std::string &objectId) {
  _player.setTargetAll(objectId);
}

void PhTimelineComponent3d::evaluateNow() {
  if (auto *s = scene())
    _player.evaluate(s);
}

void PhTimelineComponent3d::onLoad() { _timelineRef.setActive(true); }

void PhTimelineComponent3d::onUnload() { _timelineRef.setActive(false); }

void PhTimelineComponent3d::onStart() {
  syncTimelineOverride();
  // The mix clock, so the players it starts are started on their own clock.
  if (auto *audio = PhEngine::getInstance().getSubsystem<PhAudioServer>())
    _player.setClock([audio] { return audio->mixTime(); });
  if (_autoPlay)
    _player.play();
}

void PhTimelineComponent3d::onStop() { _player.stop(); }

void PhTimelineComponent3d::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  _player.advance(deltaTime);
  _player.evaluate(s);
}

PH_REGISTRATION {
  PhType<PhTimelineComponent3d>("TimelineComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Timeline")
      .type_meta(PhMeta::PresetCategory, "3D")
      .property("timelineResource", &PhTimelineComponent3d::timelineResource,
                &PhTimelineComponent3d::setTimelineResource)
      .property("timeline", &PhTimelineComponent3d::getTimeline,
                &PhTimelineComponent3d::setTimeline)
      .property("bindings", &PhTimelineComponent3d::getBindings,
                &PhTimelineComponent3d::setBindings)
      .property("targetId", &PhTimelineComponent3d::targetId,
                &PhTimelineComponent3d::setTargetId)
      .property("autoPlay", &PhTimelineComponent3d::autoPlay,
                &PhTimelineComponent3d::setAutoPlay)
      .property("loop", &PhTimelineComponent3d::loop,
                &PhTimelineComponent3d::setLoop)
      .property("speed", &PhTimelineComponent3d::speed,
                &PhTimelineComponent3d::setSpeed)
      .readonly_property("playing", &PhTimelineComponent3d::playing)
      .method("play", &PhTimelineComponent3d::play)
      .method("pause", &PhTimelineComponent3d::pause)
      .method("stop", &PhTimelineComponent3d::stop)
      .method("cue", &PhTimelineComponent3d::cue)
      .params({"time"});
}
