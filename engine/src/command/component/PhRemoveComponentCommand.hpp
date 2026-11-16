#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhNodeComponent;
class PhSceneNode;

// Detaches a component (by index) from a node, keeping it alive for redo.
// Undo puts it back where it was, not at the end: order is part of the node.
class PH_API PhRemoveComponentCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  std::shared_ptr<PhNodeComponent> _component;
  size_t _index = 0;

public:
  PhRemoveComponentCommand(PhSceneNode *node, size_t componentIndex);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Remove Component"; }
};
