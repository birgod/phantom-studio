#include "scene/graph/nodes/scene/PhTimelineMarkerNode.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimelinePlayer.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneTransport.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <atomic>
#include <mutex>
#include <vector>

namespace {
// What was read on the timeline's thread, waiting for the graph's.
struct Inbox {
  std::mutex mutex;
  std::vector<PhTimelinePlayer::Marker> markers;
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
  addExecOutput("fired");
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
  if (auto *graph = getGraph())
    if (auto *timeline = timelineOf(graph->findObjectById(id))) {
      readInto(*timeline, *inbox);
      here = true;
    }
  if (!here) {
    auto *scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    if (auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr;
        runtime && !inbox->asking.exchange(true))
      runtime->postTask([id, inbox](PhScene &scene) {
        if (auto *timeline = timelineOf(scene.findObjectById(id)))
          readInto(*timeline, *inbox);
        inbox->asking = false;
      });
  }

  std::vector<PhTimelinePlayer::Marker> markers;
  {
    std::lock_guard lock(inbox->mutex);
    markers.swap(inbox->markers);
  }
  const PhTimelinePlayer::Marker *last = nullptr;
  for (const auto &marker : markers)
    if (_impl->name.empty() || marker.name == _impl->name)
      last = &marker;
  if (!last)
    return;
  if (auto *port = findOutput("marker"))
    port->setValue(PhVariant(last->name));
  if (auto *port = findOutput("time"))
    port->setValue(PhVariant(last->time));
  trigger("fired");
}

PH_REGISTRATION {
  PhType<PhTimelineMarkerNode>("TimelineMarkerNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .type_meta(PhMeta::Description,
                 "Fires when a timeline plays through a marker.")
      .property(
          "targetId",
          [](const PhTimelineMarkerNode &n) { return n.targetId(); },
          [](PhTimelineMarkerNode &n, const std::string &v) {
            n.setTargetId(v);
          })
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description, "The object with the timeline.")
      .property(
          "markerName",
          [](const PhTimelineMarkerNode &n) { return n.markerName(); },
          [](PhTimelineMarkerNode &n, const std::string &v) {
            n.setMarkerName(v);
          })
      .meta(PhMeta::Description,
            "Only the marker with this name fires; empty, any marker.");
}
