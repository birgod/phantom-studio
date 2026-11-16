#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhSceneNode;

// Creates a new node -- of the parent's kind -- under a parent as one undoable
// step.
class PH_API PhCreateNodeCommand : public PhCommand {
  PhRef<PhSceneNode> _parentRef;
  std::string _nodeName;
  size_t _insertIndex;
  std::unique_ptr<PhSceneNode> _node; // non-null when the command owns it
  PhRef<PhSceneNode> _nodeRef;        // valid while the node is alive

public:
  PhCreateNodeCommand(PhSceneNode *parent, std::string name,
                      size_t insertIndex = SIZE_MAX);
  ~PhCreateNodeCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override {
    return _nodeName.empty() ? "Add Node" : "Add " + _nodeName;
  }

  PhSceneNode *createdNode() const { return _nodeRef.get(); }
};
