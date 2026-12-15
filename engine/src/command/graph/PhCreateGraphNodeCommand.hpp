#pragma once

#include "command/graph/PhGraphEditCommand.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <memory>
#include <string>

// Creates a graph node of the named reflected type and puts it in the graph.
//
// Like adding a component by type, the node is made here: a caller coming in
// through reflection cannot hold one until it has a place in the graph.
class PhCreateGraphNodeCommand : public PhGraphEditCommand {
  std::string _typeName;
  float _x = 0.0f;
  float _y = 0.0f;
  std::shared_ptr<PhGraphNode> _node;

public:
  PhCreateGraphNodeCommand(PhGraphScene *scene, std::string typeName,
                           float x = 0.0f, float y = 0.0f,
                           std::string groupId = {})
      : PhGraphEditCommand(scene, std::move(groupId)),
        _typeName(std::move(typeName)), _x(x), _y(y) {}

  void execute() override {
    PhGraphScene *scene = _scene.get();
    if (!scene)
      return;
    if (!_node) {
      PhTypeInfo *type = PhTypeRegistry::getTypeByName(_typeName);
      if (!type)
        return;
      PhVariant created = type->create();
      auto instance = created.getObjectRef();
      if (!instance)
        return;
      _node = std::dynamic_pointer_cast<PhGraphNode>(
          std::static_pointer_cast<PhObject>(instance));
      if (!_node)
        return;
      // A base node arrives without ports; give it a pair to connect. A
      // group's are its interface.
      if (_node->getAllPorts().empty() &&
          !dynamic_cast<PhGroupNode *>(_node.get())) {
        _node->addInput("in");
        _node->addOutput("out");
      }
      _node->setPosition({_x, _y});
    }
    if (_groupId.empty())
      scene->addNode(_node);
    else
      scene->addNodeToGroup(_groupId, _node);
  }

  void undo() override {
    PhGraphScene *scene = _scene.get();
    if (!scene || !_node)
      return;
    if (_groupId.empty())
      scene->removeNode(_node.get());
    else
      scene->removeNodeFromGroup(_groupId, _node.get());
  }

  std::string getName() const override { return "Create " + _typeName; }

  // The node this created, for a caller that wants to go on and use it.
  const std::shared_ptr<PhGraphNode> &node() const { return _node; }
};
