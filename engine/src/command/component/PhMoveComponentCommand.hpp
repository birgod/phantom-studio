#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhNodeComponent;
class PhSceneNode;

// Moves a node's component from one place among its components to another.
// The component stays attached throughout, so nothing it runs is restarted.
class PH_API PhMoveComponentCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  std::shared_ptr<PhNodeComponent> _component;
  size_t _from = 0;
  size_t _to = 0;

public:
  PhMoveComponentCommand(PhSceneNode *node, size_t from, size_t to);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Move Component"; }
};
