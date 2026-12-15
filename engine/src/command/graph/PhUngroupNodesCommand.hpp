#pragma once

#include "command/graph/PhGraphEditCommand.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <memory>
#include <string>
#include <utility>
#include <vector>

// Dissolves a group: its children move out to the enclosing container and every
// edge that crossed the boundary via an interface slot is reconnected
// directly (outside producer -> inside consumer, and vice versa). Undo
// re-groups by moving the children back into the (kept-alive) group and
// restoring the original boundary edges. Mirrors PhGroupNodesCommand in
// reverse.
class PhUngroupNodesCommand : public PhGraphEditCommand {
  std::string _targetId; // group node to dissolve

  bool _built = false;
  std::shared_ptr<PhGroupNode> _group;
  std::vector<std::shared_ptr<PhGraphNode>> _movedChildren;
  std::vector<std::shared_ptr<PhGraphConnection>> _movedInternal;
  std::vector<std::shared_ptr<PhGraphConnection>> _removedExtConns;
  std::vector<std::shared_ptr<PhGraphConnection>> _newConns;

public:
  PhUngroupNodesCommand(PhGraphScene *scene, std::string containerId,
                        std::string targetId)
      : PhGraphEditCommand(scene, std::move(containerId)),
        _targetId(std::move(targetId)) {}

  std::string whyNot() const override {
    if (const std::string why = PhGraphEditCommand::whyNot(); !why.empty())
      return why;
    const auto *group =
        dynamic_cast<PhGroupNode *>(_scene.get()->findNodeRecursive(_targetId));
    if (group && group->ownsContents() && group->runsApart())
      return "\"" + group->getName() +
             "\" runs what is in it on its own: copy its nodes out instead";
    return phWhyNotEditGroup(group);
  }

  void execute() override {
    auto *scene = _scene.get();
    auto *container = scene ? scene->containerForGroup(_groupId) : nullptr;
    if (!scene || !container)
      return;
    if (_built) {
      dissolve(*scene, *container);
      return;
    }
    build(*scene, *container);
    _built = true;
  }

  void undo() override {
    auto *scene = _scene.get();
    auto *container = scene ? scene->containerForGroup(_groupId) : nullptr;
    if (!scene || !container || !_group)
      return;
    scene->addNodeToGroup(_groupId, _group);
    for (auto &c : _newConns)
      container->detachConnection(c.get());
    for (auto &child : _movedChildren) {
      scene->detachNodeFromGroup(_groupId, child.get());
      _group->addNode(child);
    }
    for (auto &c : _movedInternal) {
      container->detachConnection(c.get());
      _group->container().addConnection(c);
    }
    for (auto &c : _removedExtConns)
      container->addConnection(c);
    scene->rebindConnections();
  }

  std::string getName() const override { return "Ungroup Nodes"; }

private:
  // Re-run the dissolve using the objects captured on the first execute.
  void dissolve(PhGraphScene &scene, PhGraphContainer &container) {
    for (auto &child : _movedChildren) {
      _group->detachNode(child.get());
      scene.addNodeToGroup(_groupId, child);
    }
    for (auto &c : _movedInternal) {
      _group->container().detachConnection(c.get());
      container.addConnection(c);
    }
    for (auto &c : _removedExtConns)
      container.detachConnection(c.get());
    for (auto &c : _newConns)
      container.addConnection(c);
    scene.detachNodeFromGroup(_groupId, _group.get());
    scene.rebindConnections();
  }

  void build(PhGraphScene &scene, PhGraphContainer &container) {
    auto *group = dynamic_cast<PhGroupNode *>(container.findNode(_targetId));
    if (!group)
      return;

    // Bridge each slot to a set of direct connections (built while the group is
    // still intact).
    for (const auto &slot : group->interfaceSlots()) {
      PhGraphPort *ext = group->findPort(slot.externalPortId);
      PhGraphInterfaceNode *anchor =
          slot.direction == PhGraphPortDirection::Input ? group->inputAnchor()
                                                        : group->outputAnchor();
      PhGraphPort *proxy =
          anchor ? anchor->findPort(slot.proxyPortId) : nullptr;
      if (!ext || !proxy)
        continue;

      if (slot.direction == PhGraphPortDirection::Input) {
        PhGraphPort *producer = nullptr;
        for (auto *c : container.getConnections())
          if (c->toPort() == ext)
            producer = c->fromPort();
        if (!producer)
          continue;
        for (auto *c : group->container().getConnections())
          if (c->fromPort() == proxy && c->toPort())
            _newConns.push_back(
                std::make_shared<PhGraphConnection>(producer, c->toPort()));
      } else {
        PhGraphPort *source = nullptr;
        for (auto *c : group->container().getConnections())
          if (c->toPort() == proxy)
            source = c->fromPort();
        if (!source)
          continue;
        for (auto *c : container.getConnections())
          if (c->fromPort() == ext && c->toPort())
            _newConns.push_back(
                std::make_shared<PhGraphConnection>(source, c->toPort()));
      }
    }

    // Children (everything but the two anchors) and the connections purely
    // among them (edges touching an anchor are boundary edges, dropped).
    auto isAnchor = [](PhGraphNode *n) {
      return dynamic_cast<PhGraphInterfaceNode *>(n) != nullptr;
    };
    std::vector<PhGraphNode *> children;
    for (auto *n : group->container().getNodes())
      if (!isAnchor(n))
        children.push_back(n);
    std::vector<PhGraphConnection *> childInternal;
    for (auto *c : group->container().getConnections()) {
      auto *from = c->fromPort() ? c->fromPort()->getNode() : nullptr;
      auto *to = c->toPort() ? c->toPort()->getNode() : nullptr;
      if (from && to && !isAnchor(from) && !isAnchor(to))
        childInternal.push_back(c);
    }

    // Apply: move children out, move their internal edges out, drop the old
    // boundary edges in the enclosing container, add the bridged edges, and
    // finally detach the (now empty of children) group — kept alive for undo.
    for (auto *child : children)
      if (auto owned = group->detachNode(child)) {
        scene.addNodeToGroup(_groupId, owned);
        _movedChildren.push_back(std::move(owned));
      }
    for (auto *c : childInternal)
      if (auto owned = group->container().detachConnection(c)) {
        container.addConnection(owned);
        _movedInternal.push_back(std::move(owned));
      }
    for (auto *c : container.connectionsForNode(group))
      if (auto owned = container.detachConnection(c))
        _removedExtConns.push_back(std::move(owned));
    for (auto &c : _newConns)
      container.addConnection(c);
    _group = std::static_pointer_cast<PhGroupNode>(
        scene.detachNodeFromGroup(_groupId, group));
    scene.rebindConnections();
  }
};
