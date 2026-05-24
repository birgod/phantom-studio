#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <string>

class PhNode3d;

class PH_API PhSetPositionCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  PhVector3f _oldPos;
  PhVector3f _newPos;

public:
  PhSetPositionCommand(PhNode3d *node, PhVector3f newPos);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Position"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
