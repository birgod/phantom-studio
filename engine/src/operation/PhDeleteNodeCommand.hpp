#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <string>

// Removes a node (and its subtree) from its parent. The command owns the node
// while it is deleted and reinserts it at its original index on undo.
template <typename NodeT> class PhDeleteNodeCommand : public PhCommand {
  PhRef<NodeT> _parentRef;
  NodeT *_savedNode = nullptr;
  size_t _childIndex = 0;
  bool _ownsNode = false;

public:
  explicit PhDeleteNodeCommand(NodeT *node) {
    if (!node)
      return;
    auto *parent = node->getParent();
    if (!parent)
      return;
    _parentRef = parent;
    for (size_t i = 0; i < parent->getChildCount(); ++i) {
      if (parent->getChild(i) == node) {
        _childIndex = i;
        break;
      }
    }
    _savedNode = node;
  }

  ~PhDeleteNodeCommand() override {
    if (_ownsNode)
      delete _savedNode;
  }

  void execute() override {
    if (!_savedNode)
      return;
    auto *parent = _savedNode->getParent();
    if (!parent) {
      parent = _parentRef.get(); // re-execute after undo
      if (!parent)
        return;
    }
    parent->removeChild(_savedNode);
    _ownsNode = true;
  }

  void undo() override {
    auto *parent = _parentRef.get();
    if (!parent || !_savedNode)
      return;
    parent->insertChild(_savedNode, _childIndex);
    _ownsNode = false;
  }

  std::string getName() const override { return "Delete Node"; }
};
