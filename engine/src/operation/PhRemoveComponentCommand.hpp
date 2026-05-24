#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

class PhNode3d;
class PhComponent3d;

class PH_API PhRemoveComponentCommand : public PhCommand {
  PhRef<PhNode3d> _nodeRef;
  std::shared_ptr<PhComponent3d> _component;
  size_t _index = 0;

public:
  PhRemoveComponentCommand(PhNode3d *node, size_t componentIndex);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Remove Component"; }
};
