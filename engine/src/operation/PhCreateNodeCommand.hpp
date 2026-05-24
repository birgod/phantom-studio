#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

class PhNode3d;

class PH_API PhCreateNodeCommand : public PhCommand {
  PhRef<PhNode3d> _parentRef;
  std::string _name;
  size_t _insertIndex;
  std::unique_ptr<PhNode3d> _node; // non-null when command owns the node
  PhRef<PhNode3d> _nodeRef;    // always valid while node is alive

public:
  PhCreateNodeCommand(PhNode3d *parent, std::string name,
                      size_t insertIndex = SIZE_MAX);
  ~PhCreateNodeCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Create Node"; }

  PhNode3d *createdNode() const { return _nodeRef.get(); }
};
