#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhQuaternion.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <cstddef>
#include <string>

class PhNode3d;

class PH_API PhMoveNodeCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  PhRef<PhNode3d> _oldParentRef;
  PhRef<PhNode3d> _newParentRef;
  size_t _oldIndex = 0;
  size_t _newIndex = 0;

  // Old local transform for undo
  PhVector3f _oldPos;
  PhQuaternionf _oldRot;
  PhVector3f _oldScale;

public:
  PhMoveNodeCommand(PhNode3d *node, PhNode3d *newParent, size_t newIndex);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Move Node"; }
};
