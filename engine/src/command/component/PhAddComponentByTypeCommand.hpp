#pragma once

#include "command/PhCommand.hpp"
#include "command/component/PhAddComponentCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>

class PhSceneNode;

// Adds a component named by its reflected type to a node of any kind, and what
// its type says is added with it.
//
// The component is made here rather than handed in, because a caller reaching
// the command through reflection has no way to hold one: an instance it
// created would belong to nobody and be gone before the command ran.
class PH_API PhAddComponentByTypeCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  std::string _typeName;
  std::optional<PhAddComponentCommand> _add; // once it is made

public:
  PhAddComponentByTypeCommand(PhSceneNode *node, std::string typeName);

  void execute() override;
  void undo() override;
  std::string name() const override { return "Add " + _typeName; }
};
