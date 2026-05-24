#include "PhSetPositionCommand.hpp"
#include "PhNode3d.hpp"

PhSetPositionCommand::PhSetPositionCommand(PhNode3d *node, PhVector3f newPos)
    : _nodeRef(node), _newPos(newPos) {
  if (node)
    _oldPos = node->transform().position();
}

void PhSetPositionCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->transform().setPosition(_newPos);
}

void PhSetPositionCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->transform().setPosition(_oldPos);
}

bool PhSetPositionCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetPositionCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhSetPositionCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetPositionCommand *>(other))
    _newPos = o->_newPos;
}
