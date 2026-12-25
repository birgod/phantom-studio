#include "command/graph/PhSwapGraphNodeCommand.hpp"

#include "command/graph/PhGraphEditCommand.hpp"
#include "graph/PhContainerNode.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphPort.hpp"

#include <algorithm>

// The one of its name, or in its place where the two have the same pins under
// names of their own.
PhGraphPort *PhSwapGraphNodeCommand::counterpart(const PhGraphNode &next,
                                                 const PhGraphPort &pin) const {
  auto *named =
      pin.isInput() ? next.findInput(pin.name()) : next.findOutput(pin.name());
  if (named && named->kind() == pin.kind())
    return named;
  const auto former =
      pin.isInput() ? pin.node()->inputs() : pin.node()->outputs();
  const auto pins = pin.isInput() ? next.inputs() : next.outputs();
  if (former.size() != pins.size())
    return nullptr;
  auto *placed = pins[std::ranges::find(former, &pin) - former.begin()];
  return placed->kind() == pin.kind() ? placed : nullptr;
}

void PhSwapGraphNodeCommand::swap(
    const std::shared_ptr<PhGraphNode> &out,
    const std::vector<std::shared_ptr<PhGraphConnection>> &outWires,
    const std::shared_ptr<PhGraphNode> &in,
    const std::vector<std::shared_ptr<PhGraphConnection>> &inWires) {
  PhGraph *scene = out->graph();
  PhGraphContainer *container = out->owningContainer();
  if (!scene || !container)
    return;
  for (const auto &wire : outWires)
    container->detachConnection(wire.get());
  scene->detachNodeFromGroup(_groupId, out.get());
  scene->addNodeToGroup(_groupId, in);
  for (const auto &wire : inWires)
    container->addConnection(wire);
  scene->rebindConnections();
}

std::string PhSwapGraphNodeCommand::whyNot() const {
  const auto *node = _node.get();
  if (!node || !node->graph())
    return "no such node";
  if (std::string why = phWhyNotEditGroup(node->parent()); !why.empty())
    return why;
  return whyNotSwap(*node);
}

void PhSwapGraphNodeCommand::execute() {
  if (_next) {
    swap(_former, _formerWires, _next, _nextWires);
    return;
  }
  PhGraphNode *node = _node.get();
  PhGraphContainer *container = node ? node->owningContainer() : nullptr;
  if (!container)
    return;
  _former = container->nodeShared(node);
  _groupId = node->parent() ? node->parent()->id() : std::string();
  auto next = replacementFor(*node);
  if (!next)
    return;
  next->setPosition(node->position());
  next->setWidth(node->width());
  next->setCollapsed(node->collapsed());

  for (auto *wire : container->connectionsForNode(node)) {
    _formerWires.push_back(container->connectionShared(wire));
    auto *from = wire->fromPort();
    auto *to = wire->toPort();
    if (from && from->node() == node)
      from = counterpart(*next, *from);
    if (to && to->node() == node)
      to = counterpart(*next, *to);
    if (from && to) {
      auto nextWire = std::make_shared<PhGraphConnection>(from, to);
      nextWire->setPoints(wire->points());
      _nextWires.push_back(std::move(nextWire));
    }
  }
  for (const auto *pin : node->inputs())
    if (auto *same = counterpart(*next, *pin);
        same && pin->isData() && same->isData() && pin->value().isValid() &&
        std::ranges::none_of(_formerWires, [&](const auto &wire) {
          return wire->toPort() == pin;
        }))
      same->setValue(pin->value());
  _next = std::move(next);
  swap(_former, _formerWires, _next, _nextWires);
}

void PhSwapGraphNodeCommand::undo() {
  if (_next)
    swap(_next, _nextWires, _former, _formerWires);
}
