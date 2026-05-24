#include "PhDeleteNodeCommand.hpp"
#include "PhNode3d.hpp"

PhDeleteNodeCommand::PhDeleteNodeCommand(PhNode3d *node) {
  if (!node)
    return;
  auto *parent = node->getParent();
  if (!parent)
    return;

  _parentRef = parent;

  // Compute the child index before execution
  for (size_t i = 0; i < parent->getChildCount(); ++i) {
    if (parent->getChild(i) == node) {
      _childIndex = i;
      break;
    }
  }

  _savedNode = node;
}

PhDeleteNodeCommand::~PhDeleteNodeCommand() { delete _savedNode; }

void PhDeleteNodeCommand::execute() {
  if (!_savedNode)
    return;
  auto *parent = _savedNode->getParent();
  if (!parent) {
    // Already detached (re-execute after undo)
    parent = _parentRef.get();
    if (!parent)
      return;
  }
  parent->removeChild(_savedNode);
  // _savedNode is now owned by this command (raw ptr, no parent)
}

void PhDeleteNodeCommand::undo() {
  auto *parent = _parentRef.get();
  if (!parent || !_savedNode)
    return;
  parent->insertChild(_savedNode, _childIndex);
  // parent now owns the node again; we still hold the raw ptr but don't delete
}
