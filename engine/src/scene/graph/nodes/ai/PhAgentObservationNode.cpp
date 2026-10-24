#include "PhAgentObservationNode.hpp"
#include "PhAgentLinks.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"

struct PhAgentObservationNode::Impl {
  std::string description;
  std::shared_ptr<PhAgentObservationState> state =
      std::make_shared<PhAgentObservationState>();
};

PhAgentObservationNode::PhAgentObservationNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Observation");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("agent", kPhAgentLinkType);
  addInput("value", "any");
}

PhAgentObservationNode::~PhAgentObservationNode() = default;

const std::string &PhAgentObservationNode::description() const {
  return _impl->description;
}
void PhAgentObservationNode::setDescription(const std::string &description) {
  if (_impl->description == description)
    return;
  _impl->description = description;
  notifyPropertyChanged("description");
}

std::shared_ptr<PhAgentObservationState> PhAgentObservationNode::state() const {
  return _impl->state;
}

uint64_t PhAgentObservationNode::revision() const {
  const PhGraphPort *value = findInput("value");
  return value ? value->revision() : 0;
}

void PhAgentObservationNode::process() { syncState(); }

void PhAgentObservationNode::syncState() {
  const PhGraphPort *value = findInput("value");
  std::lock_guard lock(_impl->state->mutex);
  _impl->state->key = phAgentKey(getName());
  _impl->state->description = _impl->description;
  _impl->state->value = value ? value->value() : PhVariant();
}

PH_REGISTRATION {
  PhType<PhAgentObservationNode>("AgentObservationNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "AI")
      .type_meta(PhMeta::Description,
                 "A value an Agent sees: wire `agent` to an Agent's `agent` "
                 "output. Shown under the node's name.")
      .property(
          "description",
          [](const PhAgentObservationNode &n) { return n.description(); },
          [](PhAgentObservationNode &n, const std::string &v) {
            n.setDescription(v);
          })
      .meta(PhMeta::Description,
            "What the value is, for the agent: units, range, what it means.");
}
