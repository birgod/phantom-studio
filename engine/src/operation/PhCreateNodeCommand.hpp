#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

// Creates a new node under a parent as one undoable step. Templated on the
// node type so 2D and 3D share a single implementation.
template <typename NodeT> class PhCreateNodeCommand : public PhCommand {
  PhRef<NodeT> _parentRef;
  std::string _nodeName;
  size_t _insertIndex;
  std::unique_ptr<NodeT> _node; // non-null when the command owns the node
  PhRef<NodeT> _nodeRef;        // valid while the node is alive

public:
  PhCreateNodeCommand(NodeT *parent, std::string name,
                      size_t insertIndex = SIZE_MAX)
      : _parentRef(parent), _nodeName(std::move(name)),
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
    parent->insertChild(_node.release(), idx);
  }

  void undo() override {
    auto *node = _nodeRef.get();
    auto *parent = node ? node->getParent() : nullptr;
    if (!node || !parent)
      return;
    parent->removeChild(node);
    _node.reset(node); // command takes ownership back
  }

  std::string getName() const override {
    return _nodeName.empty() ? "Add Node" : "Add " + _nodeName;
  }

  NodeT *createdNode() const { return _nodeRef.get(); }
};
