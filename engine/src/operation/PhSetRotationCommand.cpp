#include "PhSetRotationCommand.hpp"
#include "PhNode3d.hpp"

PhSetRotationCommand::PhSetRotationCommand(PhNode3d *node, PhQuaternionf newRot)
    : _nodeRef(node), _newRot(newRot) {
  if (node)
    _oldRot = node->transform().rotation();
}

void PhSetRotationCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->transform().setRotation(_newRot);
}

void PhSetRotationCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->transform().setRotation(_oldRot);
}

bool PhSetRotationCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetRotationCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhSetRotationCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetRotationCommand *>(other))
    _newRot = o->_newRot;
}
