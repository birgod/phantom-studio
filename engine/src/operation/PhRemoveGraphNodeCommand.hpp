#pragma once

#include "PhCommand.hpp"
#include "PhGraphConnection.hpp"
#include "PhGraphNode.hpp"
#include "PhGraphScene.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>
#include <vector>

// Removes a node and its incident connections, restoring both on undo.
class PhRemoveGraphNodeCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  PhGraphNode *_target;
  std::shared_ptr<PhGraphNode> _node;
  std::vector<std::shared_ptr<PhGraphConnection>> _removedConns;

public:
  PhRemoveGraphNodeCommand(PhGraphScene *scene, PhGraphNode *node)
      : _scene(scene), _target(node) {}

  void execute() override {
    auto *s = _scene.get();
    if (!s || !_target)
      return;
    _removedConns.clear();
    for (auto *c : s->connectionsForNode(_target))
      if (auto owned = s->detachConnection(c))
        _removedConns.push_back(std::move(owned));
    _node = s->detachNode(_target);
  }

  void undo() override {
    auto *s = _scene.get();
    if (!s || !_node)
      return;
    s->addNode(_node);
    for (auto &c : _removedConns)
      s->addConnection(c);
    s->rebindConnections();
    _removedConns.clear();
  }

  std::string getName() const override { return "Remove Node"; }
};
