#include "scene/graph/nodes/scene/PhTransportNode.hpp"

#include "PhEngine.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhObjectRegistry.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphTransportControl.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/PhSceneTransport.hpp"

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

const std::string &PhTransportNode::quantize() const {
  return _impl->control.quantize();
}
void PhTransportNode::setQuantize(const std::string &quantize) {
  if (_impl->control.setQuantize(quantize))
    notifyPropertyChanged("quantize");
}
std::string PhTransportNode::quantizeOptions() const {
  return PhGraphTransportControl::quantizeOptions();
}

void PhTransportNode::onStart() { _impl->control.reset(); }

void PhTransportNode::process() {
  const PhTransportCommands commands = _impl->control.take(*this);
  const std::string &id = _impl->targetId;
  if (id.empty())
    return;

  // A player node in this graph: on this thread, so now.
  if (auto *ownerGraph = graph())
    if (auto *object = ownerGraph->findObjectById(id)) {
      if (PhTransport *transport = phFindTransport(object)) {
        commands.applyTo(*transport);
        _impl->control.report(*this, transport->playbackState(),
                              transport->position());
      }
      return;
    }

  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  auto runtime = scenes ? scenes->findRuntimeForObject(id) : nullptr;
  if (!runtime) {
    // In no scene: a resource -- a media texture on a material. Its player
    // takes commands from any thread.
    if (PhTransport *transport =
            phFindTransport(PhObjectRegistry::find(id).get())) {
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
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .property("targetId", &PhTransportNode::targetId,
                &PhTransportNode::setTargetId)
      .meta(PhMeta::Ref, "object")
      .method("quantizeOptions", &PhTransportNode::quantizeOptions)
      .property("quantize", &PhTransportNode::quantize,
                &PhTransportNode::setQuantize)
      .meta(PhMeta::OptionsMethod, "quantizeOptions")
      .meta(PhMeta::Description,
            "Plays, restarts, stops and pauses on the next such line of the "
            "music, and goes on until then. Empty is at once.");
}
