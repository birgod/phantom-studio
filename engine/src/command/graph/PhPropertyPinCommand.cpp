#include "command/graph/PhPropertyPinCommand.hpp"

#include "command/graph/PhGraphEditCommand.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphContainer.hpp"

void PhPropertyPinCommand::attach() {
  auto *node = _node.get();
  if (!node)
    return;
  if (!_pin) {
    // The first time: a new pin. After an undo: the one taken off.
    if (!node->exposeProperty(_property))
      return;
    _done = true;
    return;
  }
  node->addPort(_pin);
  if (auto *container = node->owningContainer())
    for (auto &wire : _wires)
      container->addConnection(wire);
  _pin.reset();
  _wires.clear();
  _done = true;
}

void PhPropertyPinCommand::detach() {
  auto *node = _node.get();
  PhGraphPort *pin = node ? node->propertyPin(_property) : nullptr;
  if (!pin)
    return;
  _wires.clear();
  if (auto *container = node->owningContainer())
    for (auto *connection : container->connectionsForNode(node))
      if (connection->toPort() == pin)
        if (auto owned = container->detachConnection(connection))
          _wires.push_back(std::move(owned));
  _pin = node->detachPort(pin);
  _done = true;
}

void PhPropertyPinCommand::execute() {
  if (_exposed)
    attach();
  else
    detach();
}

void PhPropertyPinCommand::undo() {
  if (!_done)
    return;
  if (_exposed)
    detach();
  else
    attach();
}

std::string PhPropertyPinCommand::whyNot() const {
  const auto *node = _node.get();
  return node ? phWhyNotEditGroup(node->getParent()) : "no such node";
}

PH_REGISTRATION {
  PhType<PhPropertyPinCommand>("PropertyPinCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Graph")
      .base_class<PhCommand>()
      .constructor<PhGraphNode *, std::string, bool>()
      .params({"node", "property", "exposed"})
      .defaults({true});
}
