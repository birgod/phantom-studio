#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

class PhNodeComponent;
class PhSceneNode;

// Attaches a component to a node of any kind, at `index` among its
// components (past the end appends). A component of another kind is not
// attached.
class PH_API PhAddComponentCommand : public PhCommand {
  PhRef<PhSceneNode> _nodeRef;
  std::shared_ptr<PhNodeComponent> _component;
  size_t _index = SIZE_MAX;

public:
  PhAddComponentCommand(PhSceneNode *node,
                        std::shared_ptr<PhNodeComponent> component,
                        size_t index = SIZE_MAX);

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Add Component"; }
};
