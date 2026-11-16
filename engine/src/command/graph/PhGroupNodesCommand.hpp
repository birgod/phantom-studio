#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "scene/graph/PhGraphConnection.hpp"
#include "scene/graph/PhGraphContainer.hpp"
#include "scene/graph/PhGraphInterfaceNode.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Wraps a set of sibling nodes into a new PhGroupNode. Connections fully inside
// the selection move into the group; connections crossing the selection border
// are re-routed through auto-created interface slots (inputs for incoming
// edges, outputs for outgoing edges). Undo/redo toggle where the nodes live and
// which edges are attached, keeping the created group (and its ports) intact so
// endpoint ids stay stable.
class PhGroupNodesCommand : public PhCommand {
  PhRef<PhGraphScene> _scene;
  std::string _groupId; // container the selection currently lives in
  std::vector<std::string> _nodeIds;
  std::string _groupName;

  bool _built = false;
  std::shared_ptr<PhGroupNode> _group;
  std::vector<std::shared_ptr<PhGraphNode>> _movedNodes;
  std::vector<std::shared_ptr<PhGraphConnection>> _movedInternal;
  std::vector<std::shared_ptr<PhGraphConnection>> _boundaryOriginals;
  std::vector<std::shared_ptr<PhGraphConnection>> _createdInGroup;
  std::vector<std::shared_ptr<PhGraphConnection>> _createdInParent;

public:
  PhGroupNodesCommand(PhGraphScene *scene, std::string groupId,
                      std::vector<std::string> nodeIds,
                      std::string groupName = "Group")
      : _scene(scene), _groupId(std::move(groupId)),
        _nodeIds(std::move(nodeIds)), _groupName(std::move(groupName)) {}

  PhGroupNode *group() const { return _group.get(); }

  void execute() override {
    auto *scene = _scene.get();
    auto *container = scene ? scene->containerForGroup(_groupId) : nullptr;
    if (!scene || !container)
      return;
    if (_built) {
      reapply(*scene, *container);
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

    for (auto &c : _createdInParent)
      container->removeConnection(c.get());
    for (auto &node : _movedNodes) {
      _group->detachNode(node.get());
      scene->addNodeToGroup(_groupId, node);
    }
    for (auto &c : _movedInternal) {
      _group->container().detachConnection(c.get());
      container->addConnection(c);
    }
    for (auto &c : _boundaryOriginals)
      container->addConnection(c);
    scene->removeNodeFromGroup(_groupId, _group.get());
    scene->rebindConnections();
  }

  std::string getName() const override { return "Group Nodes"; }

private:
  void reapply(PhGraphScene &scene, PhGraphContainer &container) {
    scene.addNodeToGroup(_groupId, _group);
    for (auto &node : _movedNodes) {
      scene.detachNodeFromGroup(_groupId, node.get());
      _group->addNode(node);
    }
    for (auto &c : _movedInternal) {
      container.detachConnection(c.get());
      _group->container().addConnection(c);
    }
    for (auto &c : _boundaryOriginals)
      container.removeConnection(c.get());
    for (auto &c : _createdInParent)
      container.addConnection(c);
    scene.rebindConnections();
  }

  void build(PhGraphScene &scene, PhGraphContainer &container) {
    // Interface anchors belong to their group and must never be pulled into a
    // new one; drop them (and any unknown ids) from the selection.
    std::unordered_set<std::string> selected;
    _nodeIds.erase(
        std::remove_if(_nodeIds.begin(), _nodeIds.end(),
                       [&](const std::string &id) {
                         auto *n = container.findNode(id);
                         return !n || dynamic_cast<PhGraphInterfaceNode *>(n);
                       }),
        _nodeIds.end());
    selected.insert(_nodeIds.begin(), _nodeIds.end());
    if (selected.empty())
      return;

    // Classify the current edges before anything moves.
    std::vector<PhGraphConnection *> internal, inbound, outbound;
    for (auto *c : container.getConnections()) {
      auto *from = c->fromPort() ? c->fromPort()->getNode() : nullptr;
      auto *to = c->toPort() ? c->toPort()->getNode() : nullptr;
      if (!from || !to)
        continue;
      const bool fromSel = selected.count(from->getId()) > 0;
      const bool toSel = selected.count(to->getId()) > 0;
      if (fromSel && toSel)
        internal.push_back(c);
      else if (!fromSel && toSel)
        inbound.push_back(c);
      else if (fromSel && !toSel)
        outbound.push_back(c);
    }

    _group = std::make_shared<PhGroupNode>(_groupName);

    // Position at the selection centroid.
    PhVector2f centroid{0.0f, 0.0f};
    int count = 0;
    for (const auto &id : _nodeIds)
      if (auto *n = container.findNode(id)) {
        centroid = PhVector2f{centroid.x() + n->position().x(),
                              centroid.y() + n->position().y()};
        ++count;
      }
    if (count > 0)
      _group->setPosition(
          PhVector2f{centroid.x() / count, centroid.y() / count});

    scene.addNodeToGroup(_groupId, _group);

    // Move the selected nodes into the group.
    for (const auto &id : _nodeIds)
      if (auto *n = container.findNode(id))
        if (auto owned = scene.detachNodeFromGroup(_groupId, n)) {
          _group->addNode(owned);
          _movedNodes.push_back(std::move(owned));
        }

    // Move internal edges into the group.
    for (auto *c : internal)
      if (auto owned = container.detachConnection(c)) {
        _group->container().addConnection(owned);
        _movedInternal.push_back(std::move(owned));
      }

    // Inbound edges -> one input slot per distinct external producer.
    std::unordered_map<std::string, PhGraphPort *> proxyForProducer;
    for (auto *c : inbound) {
      auto *producer = c->fromPort();
      auto *sink = c->toPort();
      if (!producer || !sink)
        continue;
      PhGraphPort *proxyOut = nullptr;
      auto it = proxyForProducer.find(producer->getId());
      if (it == proxyForProducer.end()) {
        const std::string slotId =
            _group->addSlot(PhGraphPortDirection::Input, producer->getName(),
                            producer->dataType(), producer->kind());
        const auto *slot = _group->findSlot(slotId);
        auto *ext = _group->findPort(slot->externalPortId);
        proxyOut = _group->inputAnchor()->findPort(slot->proxyPortId);
        auto pc = std::make_shared<PhGraphConnection>(producer, ext);
        container.addConnection(pc);
        _createdInParent.push_back(std::move(pc));
        proxyForProducer[producer->getId()] = proxyOut;
      } else {
        proxyOut = it->second;
      }
      auto gc = std::make_shared<PhGraphConnection>(proxyOut, sink);
      _group->container().addConnection(gc);
      _createdInGroup.push_back(std::move(gc));
      if (auto owned = container.detachConnection(c))
        _boundaryOriginals.push_back(std::move(owned));
    }

    // Outbound edges -> one output slot per distinct internal source.
    std::unordered_map<std::string, PhGraphPort *> extForSource;
    for (auto *c : outbound) {
      auto *source = c->fromPort();
      auto *consumer = c->toPort();
      if (!source || !consumer)
        continue;
      PhGraphPort *ext = nullptr;
      auto it = extForSource.find(source->getId());
      if (it == extForSource.end()) {
        const std::string slotId =
            _group->addSlot(PhGraphPortDirection::Output, source->getName(),
                            source->dataType(), source->kind());
        const auto *slot = _group->findSlot(slotId);
        ext = _group->findPort(slot->externalPortId);
        auto *proxyIn = _group->outputAnchor()->findPort(slot->proxyPortId);
        auto gc = std::make_shared<PhGraphConnection>(source, proxyIn);
        _group->container().addConnection(gc);
        _createdInGroup.push_back(std::move(gc));
        extForSource[source->getId()] = ext;
      } else {
        ext = it->second;
      }
      auto pc = std::make_shared<PhGraphConnection>(ext, consumer);
      container.addConnection(pc);
      _createdInParent.push_back(std::move(pc));
      if (auto owned = container.detachConnection(c))
        _boundaryOriginals.push_back(std::move(owned));
    }

    scene.rebindConnections();
  }
};
