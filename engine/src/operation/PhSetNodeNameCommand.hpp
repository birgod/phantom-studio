#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <string>

class PhNode3d;

class PH_API PhSetNodeNameCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  std::string _oldName;
  std::string _newName;

public:
  PhSetNodeNameCommand(PhNode3d *node, std::string newName);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Rename Node"; }

  bool canMerge(const PhCommand *other) const override;
  void mergeWith(PhCommand *other) override;
};
