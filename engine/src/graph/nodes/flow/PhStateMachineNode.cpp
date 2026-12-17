#include "graph/nodes/flow/PhStateMachineNode.hpp"

#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphRun.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/run/PhGraphDefinition.hpp"
#include "graph/run/PhGraphRunRecord.hpp"
#include "reflection/PhReflection.hpp"

#include <limits>
#include <unordered_map>
#include <utility>

struct PhStateMachineNode::Impl {
  // The state to start once none goes on.
  std::string pending;
  // The pin that led to it, for the run's record.
  std::string via;
  // Whether the way to it was taken from outside.
  bool fromOutside = false;
  // The step it was asked for in.
  uint64_t askedAt = std::numeric_limits<uint64_t>::max();
  // The pulses of the exec outputs in it as of the last step: one since is
  // the way a state is started.
  std::unordered_map<std::string, uint64_t> seen;
  // The state started last.
  std::string last;
};

PhStateMachineNode::PhStateMachineNode()
    : PhStartableNode("State Machine"), _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  // What it starts with; a file's take their place as it is read.
  makeOwnContents();
  // What runs a robot goes on until it is stopped.
  inputNode()->setTimeout(0.0);
  declareOwnContents(PhAbsentPin::Remove);
}

PhStateMachineNode::~PhStateMachineNode() = default;

void PhStateMachineNode::contentsDeclared() {
  if (!isGoing())
    declareOwnContents(PhAbsentPin::KeepWired);
}

std::vector<std::string_view> PhStateMachineNode::runOutputs() const {
  auto names = PhStartableNode::runOutputs();
  names.insert(names.begin(), "state");
  return names;
}

PhStartableNode *PhStateMachineNode::goingState() const {
  for (auto *node : container().getNodes())
    if (auto *state = dynamic_cast<PhStartableNode *>(node);
        state && state->isGoing())
      return state;
  return nullptr;
}

std::string PhStateMachineNode::currentState() const {
  const auto *state = goingState();
  return state ? state->getName() : std::string();
}

const PhGraphPort *
PhStateMachineNode::wayIn(const PhStartableNode &part) const {
  const auto *start = part.findInput("start");
  if (!start)
    return nullptr;
  const PhGraphPort *way = nullptr;
  for (const auto *connection : container().getConnections())
    if (const auto *from = connection->fromPort();
        connection->toPort() == start && from) {
      const auto seen = _impl->seen.find(from->getId());
      if (seen != _impl->seen.end() && seen->second == from->revision())
        continue;
      // From outside goes first, as it does between states.
      if (from->getNode() == inputNode())
        return from;
      if (!way)
        way = from;
    }
  return way;
}

// Asked for in the same step, the way from outside goes first -- a stop is not
// lost to a state that finishes just then -- and otherwise the first; asked for
// while the last state cleans up, the last.
bool PhStateMachineNode::admits(PhStartableNode &part) {
  // One tried by hand while this waits to be started.
  if (!isGoing())
    return true;
  if (isStopping())
    return false;
  const PhGraphPort *way = wayIn(part);
  const bool outside = way && way->getNode() == inputNode();
  if (_impl->askedAt != steps() || (outside && !_impl->fromOutside)) {
    _impl->pending = part.getId();
    _impl->via =
        way ? way->getNode()->getName() + "." + way->getName() : std::string();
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
    } else if (auto *next = dynamic_cast<PhStartableNode *>(
                   container().findNode(_impl->pending))) {
      _impl->pending.clear();
      next->beginSession();
      const auto run = this->run();
      if (run && run->record)
        run->record->moved(*this, std::exchange(_impl->last, next->getName()),
                           next->getName(), std::exchange(_impl->via, {}));
      else
        _impl->last = next->getName();
    } else {
      _impl->pending.clear();
    }
  }
  for (const auto *node : container().getNodes())
    for (const auto *port : node->getOutputs())
      if (port->isExec())
        _impl->seen[port->getId()] = port->revision();
  findOutput("state")->setValue(PhVariant(currentState()));
}

void PhStateMachineNode::ended() {
  _impl->pending.clear();
  _impl->last.clear();
  _impl->askedAt = std::numeric_limits<uint64_t>::max();
  findOutput("state")->setValue(PhVariant(std::string()));
}

PH_REGISTRATION {
  PhType<PhStateMachineNode>("StateMachineNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhStartableNode>()
      .type_meta(PhMeta::Category, "Flow")
      .type_meta("label", std::string("State Machine"))
      .type_meta(
          PhMeta::Description,
          "States, one at a time. Open it and put Graphs or State "
          "Machines in it; a wire to a state's `start` is a way into it. The "
          "next state starts once the one before has cleaned up. A "
          "pulse its Graph Input declares leads from any state.")
      .readonly_property("currentState", &PhStateMachineNode::currentState)
      .meta(PhMeta::Description,
            "The state going on, or cleaning up; empty when none.")
      .readonly_property("status", &PhStateMachineNode::status)
      .meta(PhMeta::Description, "Whether it can run as it is.");
}
