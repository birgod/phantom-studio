#include "PhResizeNode2dCommand.hpp"
#include "PhNode2d.hpp"

PhResizeNode2dCommand::PhResizeNode2dCommand(PhNode2d *node, PhVector2f newSize,
                                             PhVector2f newPos)
    : _nodeRef(node), _newSize(newSize), _newPos(newPos) {
  if (node) {
    _oldSize = node->size();
    _oldPos = node->position();
  }
}

void PhResizeNode2dCommand::execute() {
  if (auto *node = _nodeRef.get()) {
    node->setSize(_newSize);
    node->setPosition(_newPos);
  }
}

void PhResizeNode2dCommand::undo() {
  if (auto *node = _nodeRef.get()) {
    node->setSize(_oldSize);
    node->setPosition(_oldPos);
  }
}

bool PhResizeNode2dCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhResizeNode2dCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhResizeNode2dCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhResizeNode2dCommand *>(other)) {
    _newSize = o->_newSize;
    _newPos = o->_newPos;
  }
}
