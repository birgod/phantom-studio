#include "PhAddComponentCommand.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"

PhAddComponentCommand::PhAddComponentCommand(
    PhNode3d *node, std::shared_ptr<PhComponent3d> component)
    : _nodeRef(node), _component(std::move(component)) {}

void PhAddComponentCommand::execute() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  node->addComponent(_component);
}

void PhAddComponentCommand::undo() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  node->detachComponent(_component.get());
}
