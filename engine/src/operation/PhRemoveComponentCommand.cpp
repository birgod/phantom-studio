#include "PhRemoveComponentCommand.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"

PhRemoveComponentCommand::PhRemoveComponentCommand(PhNode3d *node,
                                                   size_t componentIndex)
    : _nodeRef(node), _index(componentIndex) {
  if (!node)
    return;
  auto comps = node->getAllComponents();
  if (componentIndex < comps.size())
    _component = node->getComponentShared(componentIndex);
}

void PhRemoveComponentCommand::execute() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  node->detachComponent(_component.get());
}

void PhRemoveComponentCommand::undo() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  node->addComponent(_component);
}
