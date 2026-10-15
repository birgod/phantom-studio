#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <string>

// Removes a node (and its subtree) from its parent. The command owns the node
// while it is deleted and reinserts it at its original index on undo.
template <typename NodeT> class PhDeleteNodeCommand : public PhCommand {
  PhRef<NodeT> _parentRef;
  PhRef<NodeT> _nodeRef;
  NodeT *_savedNode = nullptr; // held only while deleted (_ownsNode)
  size_t _childIndex = 0;
  bool _ownsNode = false;

  // The parent's child of the node's id: what stopping play rebuilt it as.
  NodeT *rebuiltNode() const {
    auto *parent = _parentRef.get();
    for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
      if (auto *child = parent->getChild(i);
          child && child->getId() == _nodeRef.getId())
        return child;
    return nullptr;
  }

  // The node while it is in the scene. Other things than this command delete
  // nodes -- closing the scene, a script -- so it is never held by pointer
  // there. Stopping play rewinds the scene and may rebuild it as a new object
  // under the same id, so that one is looked for under the parent.
  NodeT *liveNode() const {
    if (auto *node = _nodeRef.get())
      return node;
    return rebuiltNode();
  }

public:
  explicit PhDeleteNodeCommand(NodeT *node) {
    if (!node)
      return;
    auto *parent = node->getParent();
    if (!parent)
      return;
    _parentRef = parent;
    _nodeRef = node;
    for (size_t i = 0; i < parent->getChildCount(); ++i) {
      if (parent->getChild(i) == node) {
        _childIndex = i;
        break;
      }
    }
  }

  ~PhDeleteNodeCommand() override {
    if (_ownsNode)
      delete _savedNode;
  }

  void execute() override {
    if (_ownsNode)
      return;
    auto *node = liveNode();
    auto *parent = node ? node->getParent() : nullptr;
    if (!parent)
      return;
    parent->removeChild(node);
    _savedNode = node;
    _ownsNode = true;
  }

  void undo() override {
    auto *parent = _parentRef.get();
    if (!_ownsNode || !parent)
      return;
    // Deleted during play, then play stopped: the rewind already brought it
    // back as a new object, and a second one under its id is not to be had.
    if (rebuiltNode())
      delete _savedNode;
    else
      parent->insertChild(_savedNode, _childIndex);
    _savedNode = nullptr;
    _ownsNode = false;
  }

  std::string getName() const override { return "Delete Node"; }
};
