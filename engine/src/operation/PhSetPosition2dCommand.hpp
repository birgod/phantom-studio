#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"

class PhNode2d;

class PH_API PhSetPosition2dCommand : public PhCommand {
  PhRef<PhNode2d> _nodeRef;
  PhVector2f _oldPos;
  PhVector2f _newPos;

public:
  PhSetPosition2dCommand(PhNode2d *node, PhVector2f newPos);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Position 2D"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
