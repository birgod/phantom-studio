#include "PhMoveNodeCommand.hpp"
#include "PhNode3d.hpp"

PhMoveNodeCommand::PhMoveNodeCommand(PhNode3d *node, PhNode3d *newParent,
                                     size_t newIndex)
    : _nodeRef(node), _newParentRef(newParent), _newIndex(newIndex) {
  if (!node)
    return;

  auto *oldParent = node->getParent();
  if (oldParent) {
    _oldParentRef = oldParent;
    for (size_t i = 0; i < oldParent->getChildCount(); ++i) {
      if (oldParent->getChild(i) == node) {
        _oldIndex = i;
        break;
      }
    }
  }

  _oldPos = node->transform().position();
  _oldRot = node->transform().rotation();
  _oldScale = node->transform().scale();
}

void PhMoveNodeCommand::execute() {
  auto *node = _nodeRef.get();
  auto *newParent = _newParentRef.get();
  if (!node || !newParent)
    return;

  const auto worldMatrix = node->transform().worldMatrix();
  newParent->insertChild(node, _newIndex);

  // Preserve world position by decomposing against new parent
  const auto localMatrix =
      newParent->transform().worldMatrix().inverse() * worldMatrix;
  node->transform().decompose(localMatrix);
}

void PhMoveNodeCommand::undo() {
  auto *node = _nodeRef.get();
  auto *oldParent = _oldParentRef.get();
  if (!node || !oldParent)
    return;

  oldParent->insertChild(node, _oldIndex);
  node->transform().setPosition(_oldPos);
  node->transform().setRotation(_oldRot);
  node->transform().setScale(_oldScale);
}
