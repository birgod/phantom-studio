#include "scene/graph/nodes/scene/PhTransportNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectRegistry.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneTransport.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGraphTransportControl.hpp"

#include <atomic>

namespace {
// A player's state as last read on its own thread.
struct Status {
  std::atomic<PhPlaybackState> state{PhPlaybackState::Stopped};
  std::atomic<double> position{0.0};
  // A read is on its way, so the next frame does not send another.
  std::atomic<bool> asking{false};
};
} // namespace

struct PhTransportNode::Impl {
  std::string targetId;
  PhGraphTransportControl control;
  std::shared_ptr<Status> status = std::make_shared<Status>();
};

PhTransportNode::PhTransportNode() : _impl(std::make_unique<Impl>()) {
  setName("Transport");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  PhGraphTransportControl::addPorts(*this);
  PhGraphTransportControl::addStatusPorts(*this);
}

PhTransportNode::~PhTransportNode() = default;

const std::string &PhTransportNode::targetId() const { return _impl->targetId; }
void PhTransportNode::setTargetId(const std::string &id) {
  if (_impl->targetId == id)
    return;
  _impl->targetId = id;
  _impl->status = std::make_shared<Status>();
  notifyPropertyChanged("targetId");
}

void PhTransportNode::process() {
  const PhTransportCommands commands = _impl->control.take(*this);
  const std::string &id = _impl->targetId;
  if (id.empty())
    return;

  // A player node in this graph: on this thread, so now.
  if (auto *graph = getGraph())
    if (auto *object = graph->findObjectById(id)) {
      if (PhTransport *transport = phFindTransport(object)) {
        commands.applyTo(*transport);
        _impl->control.report(*this, transport->playbackState(),
                              transport->position());
      }
      return;
    }

  auto *scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
  auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr;
  if (!runtime) {
    // In no scene: a resource -- a media texture on a material. Its player
    // takes commands from any thread.
    if (PhTransport *transport =
            phFindTransport(PhObjectRegistry::resolve(id))) {
      commands.applyTo(*transport);
      _impl->control.report(*this, transport->playbackState(),
                            transport->position());
    }
    return;
  }
  std::shared_ptr<Status> status = _impl->status;
  if (commands.any() || !status->asking.exchange(true))
    runtime->postTask([id, commands, status](PhScene &scene) {
      if (PhTransport *transport = phFindTransport(scene.findObjectById(id))) {
        commands.applyTo(*transport);
        status->state.store(transport->playbackState());
        status->position.store(transport->position());
      }
      status->asking.store(false);
    });
  _impl->control.report(*this, status->state.load(), status->position.load());
}

PH_REGISTRATION {
  PhType<PhTransportNode>("TransportNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Scene")
      .property(
          "targetId", [](const PhTransportNode &n) { return n.targetId(); },
          [](PhTransportNode &n, const std::string &v) { n.setTargetId(v); })
      .meta(PhMeta::Ref, "object");
}
