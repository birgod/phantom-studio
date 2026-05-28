#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"

class PhNode2d;

class PH_API PhSetRotation2dCommand : public PhCommand {
  PhRef<PhNode2d> _nodeRef;
  float _oldRot;
  float _newRot;

public:
  PhSetRotation2dCommand(PhNode2d *node, float newRot);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Rotation 2D"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
