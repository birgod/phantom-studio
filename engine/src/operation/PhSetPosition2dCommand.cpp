#include "PhSetPosition2dCommand.hpp"
#include "PhNode2d.hpp"

PhSetPosition2dCommand::PhSetPosition2dCommand(PhNode2d *node, PhVector2f newPos)
    : _nodeRef(node), _newPos(newPos) {
  if (node)
    _oldPos = node->position();
}

void PhSetPosition2dCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->setPosition(_newPos);
}

void PhSetPosition2dCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->setPosition(_oldPos);
}

bool PhSetPosition2dCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetPosition2dCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhSetPosition2dCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetPosition2dCommand *>(other))
    _newPos = o->_newPos;
}
