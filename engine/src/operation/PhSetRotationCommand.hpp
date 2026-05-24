#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhQuaternion.hpp"
#include "PhRef.hpp"
#include <string>

class PhNode3d;

class PH_API PhSetRotationCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  PhQuaternionf _oldRot;
  PhQuaternionf _newRot;

public:
  PhSetRotationCommand(PhNode3d *node, PhQuaternionf newRot);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Rotation"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
