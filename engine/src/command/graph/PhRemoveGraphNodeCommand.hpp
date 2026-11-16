#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <memory>
#include <string>
#include <vector>

// Removes a node and its incident connections, restoring both on undo.
class PhRemoveGraphNodeCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  PhGraphNode *_target;
  std::shared_ptr<PhGraphNode> _node;
  std::vector<std::shared_ptr<PhGraphConnection>> _removedConns;
  std::string _groupId; // empty = graph root

public:
  PhRemoveGraphNodeCommand(PhGraphScene *scene, PhGraphNode *node,
                           std::string groupId = {})
      : _scene(scene), _target(node), _groupId(std::move(groupId)) {}

  void execute() override {
    auto *s = _scene.get();
    auto *container = s ? s->containerForGroup(_groupId) : nullptr;
    if (!s || !container || !_target)
      return;
    _removedConns.clear();
    for (auto *c : container->connectionsForNode(_target))
      if (auto owned = container->detachConnection(c))
        _removedConns.push_back(std::move(owned));
    _node = s->detachNodeFromGroup(_groupId, _target);
  }

  void undo() override {
    auto *s = _scene.get();
    auto *container = s ? s->containerForGroup(_groupId) : nullptr;
    if (!s || !container || !_node)
      return;
    s->addNodeToGroup(_groupId, _node);
    for (auto &c : _removedConns)
      container->addConnection(c);
    s->rebindConnections();
    _removedConns.clear();
  }

  std::string getName() const override { return "Delete Node"; }
};
