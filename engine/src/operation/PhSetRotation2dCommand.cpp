#include "PhSetRotation2dCommand.hpp"
#include "PhNode2d.hpp"

PhSetRotation2dCommand::PhSetRotation2dCommand(PhNode2d *node, float newRot)
    : _nodeRef(node), _newRot(newRot) {
  if (node)
    _oldRot = node->rotation();
}

void PhSetRotation2dCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->setRotation(_newRot);
}

void PhSetRotation2dCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->setRotation(_oldRot);
}

bool PhSetRotation2dCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetRotation2dCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhSetRotation2dCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetRotation2dCommand *>(other))
    _newRot = o->_newRot;
}
