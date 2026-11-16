#include "command/component/PhAddComponentCommand.hpp"

#include "scene/PhNodeComponent.hpp"
#include "scene/PhSceneNode.hpp"

PhAddComponentCommand::PhAddComponentCommand(
    PhSceneNode *node, std::shared_ptr<PhNodeComponent> component, size_t index)
    : _nodeRef(node), _component(std::move(component)), _index(index) {}

void PhAddComponentCommand::execute() {
  if (auto *node = _nodeRef.get(); node && _component)
    node->insertNodeComponent(_component, _index);
}

void PhAddComponentCommand::undo() {
  // The command keeps _component alive, so plain removal is safe.
  if (auto *node = _nodeRef.get(); node && _component)
    node->removeComponent(_component.get());
}
