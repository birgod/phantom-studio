#include "PhSetScaleCommand.hpp"
#include "PhNode3d.hpp"

PhSetScaleCommand::PhSetScaleCommand(PhNode3d *node, PhVector3f newScale)
    : _nodeRef(node), _newScale(newScale) {
  if (node)
    _oldScale = node->transform().scale();
}

void PhSetScaleCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->transform().setScale(_newScale);
}

void PhSetScaleCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->transform().setScale(_oldScale);
}

bool PhSetScaleCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetScaleCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhSetScaleCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetScaleCommand *>(other))
    _newScale = o->_newScale;
}
