#include "scene/graph/nodes/scene/PhTimelineMarkerNode.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "core/PhObjectMeta.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneTransport.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace {
// What was read on the timeline's thread, waiting for the graph's.
struct Inbox {
  std::mutex mutex;
  std::vector<PhTimelinePlayer::Marker> markers;
  std::vector<std::string> inside;
  uint64_t seen = 0; // the newest sequence read
  bool started = false;
  std::atomic<bool> asking{false};
};

PhTimelinePlayer *timelineOf(PhObject *object) {
  return dynamic_cast<PhTimelinePlayer *>(phFindTransport(object));
}

// Markers after the last read; the first read only learns where the log is,
// so markers played before the graph started are not news.
void readInto(PhTimelinePlayer &timeline, Inbox &inbox) {
  std::lock_guard lock(inbox.mutex);
  inbox.inside = timeline.markersInside();
  if (!inbox.started) {
    inbox.started = true;
    inbox.seen = timeline.markerSequence();
    return;
  }
  for (auto &marker : timeline.markersSince(inbox.seen)) {
    inbox.seen = marker.sequence;
    inbox.markers.push_back(std::move(marker));
  }
}
} // namespace

struct PhTimelineMarkerNode::Impl {
  std::string targetId;
  std::string name;
  std::shared_ptr<Inbox> inbox = std::make_shared<Inbox>();
};

PhTimelineMarkerNode::PhTimelineMarkerNode() : _impl(std::make_unique<Impl>()) {
  setName("Timeline Marker");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("marker", "string");
  addOutput("time", "number");
  addOutput("inside", "bool");
  addExecOutput("fired");
  addExecOutput("ended");
}

PhTimelineMarkerNode::~PhTimelineMarkerNode() = default;

const std::string &PhTimelineMarkerNode::targetId() const {
  return _impl->targetId;
}
void PhTimelineMarkerNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  _impl->targetId = id;
  _impl->inbox = std::make_shared<Inbox>();
  notifyPropertyChanged("targetId");
}

const std::string &PhTimelineMarkerNode::markerName() const {
  return _impl->name;
}
void PhTimelineMarkerNode::setMarkerName(const std::string &name) {
  if (_impl->name == name)
    return;
  _impl->name = name;
  notifyPropertyChanged("markerName");
}

void PhTimelineMarkerNode::onStart() {
  PhGraphNode::onStart();
  _impl->inbox = std::make_shared<Inbox>();
}

void PhTimelineMarkerNode::process() {
  const std::string &id = _impl->targetId;
  if (id.empty())
    return;
  std::shared_ptr<Inbox> inbox = _impl->inbox;
  bool here = false;
  if (auto *ownerGraph = graph())
    if (auto *timeline = timelineOf(ownerGraph->findObjectById(id))) {
      readInto(*timeline, *inbox);
      here = true;
    }
  if (!here) {
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    if (auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr;
        runtime && !inbox->asking.exchange(true))
      runtime->postTask([id, inbox](PhScene &scene) {
        if (auto *timeline = timelineOf(scene.findObjectById(id)))
          readInto(*timeline, *inbox);
        inbox->asking = false;
      });
  }

  const auto isMeant = [this](const std::string &name) {
    return _impl->name.empty() || name == _impl->name;
  };
  std::vector<PhTimelinePlayer::Marker> markers;
  bool inside = false;
  {
    std::lock_guard lock(inbox->mutex);
    markers.swap(inbox->markers);
    inside = std::ranges::any_of(inbox->inside, isMeant);
  }
  if (auto *port = findOutput("inside"); !(port->value() == PhVariant(inside)))
    port->setValue(PhVariant(inside));
  const PhTimelinePlayer::Marker *last = nullptr;
  bool fired = false;
  bool ended = false;
  for (const auto &marker : markers)
    if (isMeant(marker.name)) {
      last = &marker;
      (marker.ends ? ended : fired) = true;
    }
  if (!last)
    return;
  if (auto *port = findOutput("marker"))
    port->setValue(PhVariant(last->name));
  if (auto *port = findOutput("time"))
    port->setValue(PhVariant(last->time));
  if (ended)
    trigger("ended");
  if (fired)
    trigger("fired");
}

PH_REGISTRATION {
  PhType<PhTimelineMarkerNode>("TimelineMarkerNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Fires when a timeline plays through a marker, and says while "
                "it is inside one with a length.")
      .property("targetId", &PhTimelineMarkerNode::targetId,
                &PhTimelineMarkerNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description, "The object with the timeline.")
      .property("markerName", &PhTimelineMarkerNode::markerName,
                &PhTimelineMarkerNode::setMarkerName)
      .meta(PhMeta::Description,
            "Only the marker with this name fires; empty, any marker.");
}
