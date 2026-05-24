#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include "PhVector.hpp"
#include <string>

class PhNode3d;

class PH_API PhSetScaleCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  PhVector3f _oldScale;
  PhVector3f _newScale;

public:
  PhSetScaleCommand(PhNode3d *node, PhVector3f newScale);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Scale"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
