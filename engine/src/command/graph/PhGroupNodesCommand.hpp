#pragma once

#include "command/graph/PhGraphEditCommand.hpp"
#include "graph/PhGraph.hpp"
#include "graph/PhGraphConnection.hpp"
#include "graph/PhGraphContainer.hpp"
#include "graph/PhGraphInterfaceNode.hpp"
#include "graph/PhGraphNode.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhGroupNode.hpp"
#include "graph/nodes/graph/PhGraphInputNode.hpp"
#include "graph/nodes/graph/PhGraphOutputNode.hpp"
#include "graph/run/PhGraphConversion.hpp"
#include "math/PhVector.hpp"

#include <algorithm>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Wraps a set of sibling nodes into a new Group. Connections fully inside the
// selection move into the group; connections crossing the selection border
// are re-routed through what its Graph Input and Output declare (an input for
// each outside producer, an output for each inside source). Undo/redo toggle
// where the nodes live and which edges are attached, keeping the created group
// (and its ports) intact so endpoint ids stay stable.
class PhGroupNodesCommand : public PhGraphEditCommand {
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
  PhGroupNodesCommand(PhGraph *scene, std::string groupId,
                      std::vector<std::string> nodeIds,
                      std::string groupName = "Group")
      : PhGraphEditCommand(scene, std::move(groupId)),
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
  void reapply(PhGraph &scene, PhGraphContainer &container) {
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

  void build(PhGraph &scene, PhGraphContainer &container) {
    // Interface anchors belong to their group and must never be pulled into a
    // new one; drop them (and any unknown ids) from the selection.
    std::unordered_set<std::string> selected;
    _nodeIds.erase(
        std::remove_if(_nodeIds.begin(), _nodeIds.end(),
                       [&](const std::string &id) {
                         auto *n = container.findNode(id);
                         // Nor the ends of the graph they are in.
                         return !n || dynamic_cast<PhGraphInterfaceNode *>(n) ||
                                dynamic_cast<PhGraphInputNode *>(n) ||
                                dynamic_cast<PhGraphOutputNode *>(n);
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

    // Position at the selection centroid, its ends either side of it.
    PhVector2f centroid{0.0f, 0.0f};
    float left = 0.0f, right = 0.0f;
    int count = 0;
    for (const auto &id : _nodeIds)
      if (auto *n = container.findNode(id)) {
        const float x = n->position().x();
        left = count ? std::min(left, x) : x;
        right = count ? std::max(right, x) : x;
        centroid =
            PhVector2f{centroid.x() + x, centroid.y() + n->position().y()};
        ++count;
      }
    if (count > 0)
      centroid = PhVector2f{centroid.x() / count, centroid.y() / count};
    _group->setPosition(centroid);
    PhGraphInputNode *input = nullptr;
    PhGraphOutputNode *output = nullptr;
    for (auto *node : _group->container().getNodes()) {
      if (auto *in = dynamic_cast<PhGraphInputNode *>(node))
        input = in;
      if (auto *out = dynamic_cast<PhGraphOutputNode *>(node))
        output = out;
    }
    input->setPosition(PhVector2f{left - 280.0f, centroid.y()});
    output->setPosition(PhVector2f{right + 280.0f, centroid.y()});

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

    // What it declares: one input per outside producer, one output per inside
    // source, by their pins' names.
    const auto line = [](const std::string &name, const PhGraphPort &port) {
      return name + " (" + (port.isExec() ? "pulse" : port.dataType()) + ")";
    };
    std::vector<std::string> inputNames, outputNames, inputLines, outputLines;
    std::unordered_map<std::string, std::string> nameOfProducer, nameOfSource;
    for (auto *c : inbound)
      if (auto *producer = c->fromPort();
          producer && c->toPort() &&
          !nameOfProducer.contains(producer->getId())) {
        const auto name = phDeclaredName(producer->getName(), inputNames);
        inputNames.push_back(name);
        inputLines.push_back(line(name, *producer));
        nameOfProducer[producer->getId()] = name;
      }
    for (auto *c : outbound)
      if (auto *source = c->fromPort();
          source && c->toPort() && !nameOfSource.contains(source->getId())) {
        const auto name = phDeclaredName(source->getName(), outputNames);
        outputNames.push_back(name);
        outputLines.push_back(line(name, *source));
        nameOfSource[source->getId()] = name;
      }
    input->setInputs(inputLines);
    output->setOutputs(outputLines);

    std::unordered_set<std::string> fed;
    for (auto *c : inbound) {
      auto *producer = c->fromPort();
      auto *sink = c->toPort();
      if (!producer || !sink)
        continue;
      const std::string &name = nameOfProducer[producer->getId()];
      if (fed.insert(name).second) {
        auto pc = std::make_shared<PhGraphConnection>(producer,
                                                      _group->findInput(name));
        container.addConnection(pc);
        _createdInParent.push_back(std::move(pc));
      }
      auto gc =
          std::make_shared<PhGraphConnection>(input->findOutput(name), sink);
      _group->container().addConnection(gc);
      _createdInGroup.push_back(std::move(gc));
      if (auto owned = container.detachConnection(c))
        _boundaryOriginals.push_back(std::move(owned));
    }

    std::unordered_set<std::string> given;
    for (auto *c : outbound) {
      auto *source = c->fromPort();
      auto *consumer = c->toPort();
      if (!source || !consumer)
        continue;
      const std::string &name = nameOfSource[source->getId()];
      if (given.insert(name).second) {
        auto gc = std::make_shared<PhGraphConnection>(source,
                                                      output->findInput(name));
        _group->container().addConnection(gc);
        _createdInGroup.push_back(std::move(gc));
      }
      auto pc = std::make_shared<PhGraphConnection>(_group->findOutput(name),
                                                    consumer);
      container.addConnection(pc);
      _createdInParent.push_back(std::move(pc));
      if (auto owned = container.detachConnection(c))
        _boundaryOriginals.push_back(std::move(owned));
    }

    scene.rebindConnections();
  }
};
