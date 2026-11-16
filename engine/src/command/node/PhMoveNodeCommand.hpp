#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <cstddef>
#include <string>

class PhSceneNode;

// Reparents a node to a new parent at a given index, keeping where it is in
// the world when its kind can (PhSceneNode::moveKeepingPlace). The previous
// local transform is captured through reflection and restored on undo.
class PH_API PhMoveNodeCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  PhRef<PhSceneNode> _oldParentRef;
  PhRef<PhSceneNode> _newParentRef;
  size_t _oldIndex = 0;
  size_t _newIndex = 0;
  PhVariant _oldPos;
  PhVariant _oldRot;
  PhVariant _oldScale;

public:
  PhMoveNodeCommand(PhSceneNode *node, PhSceneNode *newParent, size_t newIndex);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Move Node"; }
};
