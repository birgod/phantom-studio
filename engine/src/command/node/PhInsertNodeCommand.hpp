#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhSceneNode;

// Inserts a fully-built node (and its components) under a parent as one
// undoable step. The command owns the node while it is detached, so any
// components and bindings already attached survive undo/redo. Used for
// asset-drop flows that prepare a node before adding it to the scene.
class PH_API PhInsertNodeCommand : public PhCommand {
  PhRef<PhSceneNode> _parentRef;
  size_t _insertIndex;
  std::unique_ptr<PhSceneNode> _node; // owns the node while detached
  PhRef<PhSceneNode> _nodeRef;        // valid while the node is alive
  std::string _label;

  PhSceneNode *rebuiltNode() const;

public:
  PhInsertNodeCommand(PhSceneNode *parent, std::unique_ptr<PhSceneNode> node,
                      std::string label = "Add Node",
                      size_t insertIndex = SIZE_MAX);
  ~PhInsertNodeCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return _label; }

  PhSceneNode *insertedNode() const { return _nodeRef.get(); }
};
