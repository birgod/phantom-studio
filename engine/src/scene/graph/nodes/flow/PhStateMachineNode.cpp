#include "scene/graph/nodes/flow/PhStateMachineNode.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/graph/PhGraphInputNode.hpp"
#include "scene/graph/run/PhGraphDefinition.hpp"

#include <limits>
#include <unordered_map>

struct PhStateMachineNode::Impl {
  // The state to start once none goes on.
  std::string pending;
  // Whether the way to it was taken from outside.
  bool fromOutside = false;
  // The step it was asked for in.
  uint64_t askedAt = std::numeric_limits<uint64_t>::max();
  // The Graph Input's pulses as of the last step: one since is from outside.
  std::unordered_map<std::string, uint64_t> seen;
};

PhStateMachineNode::PhStateMachineNode()
    : PhStateNode("State Machine"), _impl(std::make_unique<Impl>()) {
  // What runs a robot goes on until it is stopped.
  inputNode()->setTimeout(0.0);
  declare(PhAbsentPin::Remove); // with its own pins, which the State's had not
}

PhStateMachineNode::~PhStateMachineNode() = default;

std::vector<std::string_view> PhStateMachineNode::runOutputs() const {
  auto names = PhStateNode::runOutputs();
  names.insert(names.begin(), "state");
  return names;
}

PhGraphTaskNode *PhStateMachineNode::goingState() const {
  for (auto *node : container().getNodes())
    if (auto *state = dynamic_cast<PhGraphTaskNode *>(node);
        state && state->isGoing())
      return state;
  return nullptr;
}

std::string PhStateMachineNode::currentState() const {
  const auto *state = goingState();
  return state ? state->getName() : std::string();
}

bool PhStateMachineNode::fromOutside(const PhGraphTaskNode &part) const {
  const auto *input = inputNode();
  const auto *start = part.findInput("start");
  if (!input || !start)
    return false;
  for (const auto *connection : container().getConnections())
    if (const auto *from = connection->fromPort();
        connection->toPort() == start && from && from->getNode() == input) {
      const auto seen = _impl->seen.find(from->getId());
      if (seen == _impl->seen.end() || seen->second != from->revision())
        return true;
    }
  return false;
}

// Asked for in the same step, the way from outside goes first -- a stop is not
// lost to a state that finishes just then -- and otherwise the first; asked for
// while the last state cleans up, the last.
bool PhStateMachineNode::admits(PhGraphTaskNode &part) {
  // One tried by hand while this waits to be started.
  if (!isGoing())
    return true;
  if (isStopping())
    return false;
  const bool outside = fromOutside(part);
  if (_impl->askedAt != steps() || (outside && !_impl->fromOutside)) {
    _impl->pending = part.getId();
    _impl->fromOutside = outside;
    _impl->askedAt = steps();
  }
  return false;
}

void PhStateMachineNode::stepped() {
  if (!_impl->pending.empty() && !isStopping()) {
    if (auto *going = goingState()) {
      if (!going->isStopping())
        going->cancel();
    } else if (auto *next = dynamic_cast<PhGraphTaskNode *>(
                   container().findNode(_impl->pending))) {
      _impl->pending.clear();
      next->startTask();
    } else {
      _impl->pending.clear();
    }
  }
  if (const auto *input = inputNode())
    for (const auto *port : input->getOutputs())
      _impl->seen[port->getId()] = port->revision();
  findOutput("state")->setValue(PhVariant(currentState()));
}

void PhStateMachineNode::ended() {
  _impl->pending.clear();
  _impl->askedAt = std::numeric_limits<uint64_t>::max();
  findOutput("state")->setValue(PhVariant(std::string()));
}

PH_REGISTRATION {
  PhType<PhStateMachineNode>("StateMachineNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhStateNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta("label", std::string("State Machine"))
      .type_meta(PhMeta::Description,
                 "States, one at a time. Open it and put States or Task graphs "
                 "in it; a wire to a state's `start` is a way into it. The "
                 "next state starts once the one before has cleaned up. A "
                 "pulse its Graph Input declares leads from any state.")
      .readonly_property("currentState", &PhStateMachineNode::currentState)
      .meta(PhMeta::Description,
            "The state going on, or cleaning up; empty when none.");
}
