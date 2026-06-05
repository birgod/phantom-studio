#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

// Creates a node carrying a single preset component as one undoable step.
template <typename NodeT>
class PhInstantiateNodePresetCommand : public PhCommand {
  using CompT = typename NodeT::ComponentType;
  PhRef<NodeT> _parentRef;
  std::string _nodeName;
  std::string _label;
  std::shared_ptr<CompT> _component;
  size_t _insertIndex;
  std::unique_ptr<NodeT> _node; // non-null when command owns the node
  PhRef<NodeT> _nodeRef;        // valid while the node is alive
  bool _componentAttached = false;

public:
  PhInstantiateNodePresetCommand(NodeT *parent, std::string nodeName,
                                 std::shared_ptr<CompT> component,
                                 std::string label,
                                 size_t insertIndex = SIZE_MAX)
      : _parentRef(parent), _nodeName(std::move(nodeName)),
        _label(std::move(label)), _component(std::move(component)),
        _insertIndex(insertIndex) {}

  void execute() override {
    auto *parent = _parentRef.get();
    if (!parent)
      return;
    if (!_node) {
      _node = std::make_unique<NodeT>(_nodeName);
      _nodeRef = _node.get();
    }
    const size_t idx =
        _insertIndex == SIZE_MAX ? parent->getChildCount() : _insertIndex;
    auto *node = _node.release();
    parent->insertChild(node, idx);

    // Attach once the node is in the tree so scene/lifecycle hooks fire; the
    // component then stays attached across undo/redo.
    if (!_componentAttached && _component) {
      node->addComponent(_component);
      _componentAttached = true;
    }
  }

  void undo() override {
    auto *node = _nodeRef.get();
    auto *parent = node ? node->getParent() : nullptr;
    if (!node || !parent)
      return;
    parent->removeChild(node);
    _node.reset(node); // command takes ownership back
  }

  std::string getName() const override { return _label; }

  NodeT *createdNode() const { return _nodeRef.get(); }
};
