#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <string>

class PhNode3d;

class PH_API PhSetNodeActiveCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  bool _oldActive = true;
  bool _newActive = true;

public:
  PhSetNodeActiveCommand(PhNode3d *node, bool active);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Set Node Active"; }
};
