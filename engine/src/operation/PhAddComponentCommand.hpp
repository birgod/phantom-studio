#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

class PhNode3d;
class PhComponent3d;

class PH_API PhAddComponentCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  std::shared_ptr<PhComponent3d> _component;

public:
  PhAddComponentCommand(PhNode3d *node, std::shared_ptr<PhComponent3d> component);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Add Component"; }
};
