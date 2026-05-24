#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <string>

class PhNode3d;

class PH_API PhDeleteNodeCommand : public PhCommand {
  PhRef<PhNode3d> _parentRef;
  PhNode3d *_savedNode = nullptr; // owned by command when deleted
  size_t _childIndex = 0;

public:
  explicit PhDeleteNodeCommand(PhNode3d *node);
  ~PhDeleteNodeCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Delete Node"; }
};
