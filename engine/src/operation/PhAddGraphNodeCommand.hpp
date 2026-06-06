#pragma once

#include "PhCommand.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>
#include <utility>

// Adds a pre-built node to a graph as one undoable step.
class PhAddGraphNodeCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::shared_ptr<PhGraphNode> _node;

public:
  PhAddGraphNodeCommand(PhGraphScene *scene, std::shared_ptr<PhGraphNode> node)
      : _scene(scene), _node(std::move(node)) {}

  void execute() override {
    if (auto *s = _scene.get())
      s->addNode(_node);
  }

  void undo() override {
    if (auto *s = _scene.get())
      s->detachNode(_node.get());
  }

  std::string getName() const override { return "Add Node"; }

  PhGraphNode *node() const { return _node.get(); }
};
