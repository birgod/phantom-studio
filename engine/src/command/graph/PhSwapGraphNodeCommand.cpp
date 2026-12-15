#include "command/graph/PhSwapGraphNodeCommand.hpp"

#include "command/graph/PhGraphEditCommand.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <algorithm>

// The one of its name, or in its place where the two have the same pins under
// names of their own.
PhGraphPort *PhSwapGraphNodeCommand::counterpart(const PhGraphNode &next,
                                                 const PhGraphPort &pin) const {
  auto *named = pin.isInput() ? next.findInput(pin.getName())
                              : next.findOutput(pin.getName());
  if (named && named->kind() == pin.kind())
    return named;
  const auto former =
      pin.isInput() ? pin.getNode()->getInputs() : pin.getNode()->getOutputs();
  const auto pins = pin.isInput() ? next.getInputs() : next.getOutputs();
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
  PhGraphScene *scene = out->getGraph();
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
  if (!node || !node->getGraph())
    return "no such node";
  if (std::string why = phWhyNotEditGroup(node->getParent()); !why.empty())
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
  _groupId = node->getParent() ? node->getParent()->getId() : std::string();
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
    if (from && from->getNode() == node)
      from = counterpart(*next, *from);
    if (to && to->getNode() == node)
      to = counterpart(*next, *to);
    if (from && to)
      _nextWires.push_back(std::make_shared<PhGraphConnection>(from, to));
  }
  for (const auto *pin : node->getInputs())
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
