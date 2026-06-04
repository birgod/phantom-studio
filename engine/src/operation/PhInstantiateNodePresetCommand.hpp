#pragma once

#include "PhApi.hpp"
#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

class PhNode3d;
class PhComponent3d;

// Creates a node carrying a single preset component as one undoable step.
class PH_API PhInstantiateNodePresetCommand : public PhCommand {
  PhRef<PhNode3d> _parentRef;
  std::string _nodeName;
  std::string _label;
  std::shared_ptr<PhComponent3d> _component;
  size_t _insertIndex;
  std::unique_ptr<PhNode3d> _node; // non-null when command owns the node
  PhRef<PhNode3d> _nodeRef;        // always valid while node is alive
  bool _componentAttached = false;

public:
  PhInstantiateNodePresetCommand(PhNode3d *parent, std::string nodeName,
                                 std::shared_ptr<PhComponent3d> component,
                                 std::string label,
                                 size_t insertIndex = SIZE_MAX);
  ~PhInstantiateNodePresetCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return _label; }

  PhNode3d *createdNode() const { return _nodeRef.get(); }
};
