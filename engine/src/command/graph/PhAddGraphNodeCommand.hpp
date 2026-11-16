#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>
#include <string>
#include <utility>

// Adds a pre-built node to a graph as one undoable step.
class PhAddGraphNodeCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::shared_ptr<PhGraphNode> _node;
  std::string _groupId; // empty = graph root

public:
  PhAddGraphNodeCommand(PhGraphScene *scene, std::shared_ptr<PhGraphNode> node,
                        std::string groupId = {})
      : _scene(scene), _node(std::move(node)), _groupId(std::move(groupId)) {}

  void execute() override {
    if (auto *s = _scene.get())
      s->addNodeToGroup(_groupId, _node);
  }

  void undo() override {
    if (auto *s = _scene.get())
      s->detachNodeFromGroup(_groupId, _node.get());
  }

  std::string getName() const override { return "Add Node"; }

  PhGraphNode *node() const { return _node.get(); }
};
