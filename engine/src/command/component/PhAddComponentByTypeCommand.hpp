#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhNodeComponent;
class PhSceneNode;

// Adds a component named by its reflected type to a node of any kind.
//
// The component is made here rather than handed in, because a caller reaching
// the command through reflection has no way to hold one: an instance it
// created would belong to nobody and be gone before the command ran.
class PH_API PhAddComponentByTypeCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  std::string _typeName;
  std::shared_ptr<PhNodeComponent> _component;

public:
  PhAddComponentByTypeCommand(PhSceneNode *node, std::string typeName);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Add " + _typeName; }
};
