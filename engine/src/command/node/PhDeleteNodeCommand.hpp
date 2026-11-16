#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>

class PhSceneNode;

// Removes a node (and its subtree) from its parent. The command owns the node
// while it is deleted and reinserts it at its original index on undo.
class PH_API PhDeleteNodeCommand : public PhCommand {
  PhRef<PhSceneNode> _parentRef;
  PhRef<PhSceneNode> _nodeRef;
  std::unique_ptr<PhSceneNode> _savedNode; // held only while deleted
  size_t _childIndex = 0;

  PhSceneNode *rebuiltNode() const;
  PhSceneNode *liveNode() const;

public:
  explicit PhDeleteNodeCommand(PhSceneNode *node);
  ~PhDeleteNodeCommand() override;

  void execute() override;
  void undo() override;
  std::string getName() const override { return "Delete Node"; }
};
