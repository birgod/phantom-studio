#include "PhSetNodeActiveCommand.hpp"
#include "PhNode3d.hpp"

PhSetNodeActiveCommand::PhSetNodeActiveCommand(PhNode3d *node, bool active)
    : _nodeRef(node), _newActive(active) {
  if (node)
    _oldActive = node->isActive();
}

void PhSetNodeActiveCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->setActive(_newActive);
}

void PhSetNodeActiveCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->setActive(_oldActive);
}
