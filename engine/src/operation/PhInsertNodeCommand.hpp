#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

// Inserts a fully-built node (and its components) under a parent as one
// undoable step. The command owns the node while it is detached, so any
// components and bindings already attached survive undo/redo. Used for
// asset-drop flows that prepare a node before adding it to the scene.
template <typename NodeT> class PhInsertNodeCommand : public PhCommand {
  PhRef<NodeT> _parentRef;
  size_t _insertIndex;
  std::unique_ptr<NodeT> _node; // owns the node while detached
  PhRef<NodeT> _nodeRef;        // valid while the node is alive
  std::string _label;

  // The parent's child of the node's id: stopping play rewinds the scene and
  // may rebuild the node as a new object under the same id.
  NodeT *rebuiltNode() const {
    auto *parent = _parentRef.get();
    for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
      if (auto *child = parent->getChild(i);
          child && child->getId() == _nodeRef.getId())
        return child;
    return nullptr;
  }

public:
  PhInsertNodeCommand(NodeT *parent, std::unique_ptr<NodeT> node,
                      std::string label = "Add Node",
                      size_t insertIndex = SIZE_MAX)
      : _parentRef(parent), _insertIndex(insertIndex), _node(std::move(node)),
        _label(std::move(label)) {
    _nodeRef = _node.get();
  }

  void execute() override {
    auto *parent = _parentRef.get();
    if (!parent || !_node)
      return;
    // Undone during play, then play stopped: the rewind already brought it
    // back as a new object, and a second one under its id is not to be had.
    if (rebuiltNode()) {
      _node.reset();
      return;
    }
    const size_t idx =
        _insertIndex == SIZE_MAX ? parent->getChildCount() : _insertIndex;
    parent->insertChild(_node.release(), idx);
  }

  void undo() override {
    if (_node)
      return;
    auto *node = _nodeRef.get();
    if (!node)
      node = rebuiltNode();
    auto *parent = node ? node->getParent() : nullptr;
    if (!node || !parent)
      return;
    parent->removeChild(node);
    _node.reset(node); // command takes ownership back
  }

  std::string getName() const override { return _label; }

  NodeT *insertedNode() const { return _nodeRef.get(); }
};
