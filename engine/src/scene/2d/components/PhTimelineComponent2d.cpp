#include "PhTimelineComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhScene.hpp"
#include "PhTimelineResource.hpp"
#include "PhTransportProvider.hpp"

PhTimelineComponent2d::PhTimelineComponent2d() { setName("Timeline"); }

PhTimelineComponent2d::~PhTimelineComponent2d() = default;

PhScene *PhTimelineComponent2d::scene() const {
  PhNode2d *node = getNode();
  return node ? node->getScene() : nullptr;
}

PhSharedRef<PhTimelineResource>
PhTimelineComponent2d::timelineResource() const {
  return _timelineRef.shared();
}

void PhTimelineComponent2d::setTimelineResource(
    PhSharedRef<PhTimelineResource> resource) {
  if (_timelineRef.shared() == resource.shared())
    return;
  _timelineRef.set(resource.shared());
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

std::string PhTimelineComponent2d::targetId() const {
  for (const auto &b : _player.bindings())
    if (!b.objectId().empty())
      return b.objectId();
  return {};
}

void PhTimelineComponent2d::setTargetId(const std::string &objectId) {
  _player.setTargetAll(objectId);
}

void PhTimelineComponent2d::syncTransports() {
  PhScene *s = scene();
  if (!s)
    return;
  for (const auto &track : _player.activeTimeline().tracks()) {
    if (track.kind != PhTimelineTrackKind::Media &&
        track.kind != PhTimelineTrackKind::Audio)
      continue;
    for (const auto &clip : track.clips) {
      if (clip.reference.empty())
        continue;
      auto *node = dynamic_cast<PhNode2d *>(s->findObjectById(clip.reference));
      if (!node)
        continue;
      if (auto *provider = node->getComponent<PhTransportProvider>())
        _player.setTransport(clip.reference, provider->transport());
    }
  }
}

void PhTimelineComponent2d::evaluateNow() {
  if (auto *s = scene()) {
    syncTransports();
    _player.evaluate(s);
  }
}

void PhTimelineComponent2d::onLoad() { _timelineRef.setActive(true); }

void PhTimelineComponent2d::onUnload() { _timelineRef.setActive(false); }

void PhTimelineComponent2d::onStart() {
  syncTimelineOverride();
  syncTransports();
  if (auto *s = scene())
    _player.resolve(s);
  if (_autoPlay)
    _player.play();
}

void PhTimelineComponent2d::onUpdate(double deltaTime) {
  auto *s = scene();
  if (!s)
    return;
  _player.advance(deltaTime);
  _player.evaluate(s);
}

PH_REGISTRATION {
  PhType<PhTimelineComponent2d>("PhTimelineComponent2d")
      .module("Phantom.Scene2d")
      .constructor<>()
      .base_class<PhComponent2d>()
      .type_meta(PhMeta::NodePreset, "Timeline")
      .type_meta(PhMeta::PresetCategory, "2D")
      .property("timelineResource", &PhTimelineComponent2d::timelineResource,
                &PhTimelineComponent2d::setTimelineResource)
      .property("timeline", &PhTimelineComponent2d::getTimeline,
                &PhTimelineComponent2d::setTimeline)
      .property("bindings", &PhTimelineComponent2d::getBindings,
                &PhTimelineComponent2d::setBindings)
      .property("targetId", &PhTimelineComponent2d::targetId,
                &PhTimelineComponent2d::setTargetId)
      .property("autoPlay", &PhTimelineComponent2d::autoPlay,
                &PhTimelineComponent2d::setAutoPlay)
      .property("loop", &PhTimelineComponent2d::loop,
                &PhTimelineComponent2d::setLoop)
      .property("speed", &PhTimelineComponent2d::speed,
                &PhTimelineComponent2d::setSpeed)
      .readonly_property("playing", &PhTimelineComponent2d::playing)
      .method("play", &PhTimelineComponent2d::play)
      .method("pause", &PhTimelineComponent2d::pause)
      .method("stop", &PhTimelineComponent2d::stop);
}
