#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

// Detaches a component (by index) from a node, keeping it alive for redo.
// Undo puts it back where it was, not at the end: order is part of the node.
template <typename NodeT> class PhRemoveComponentCommand : public PhCommand {
  using CompT = typename NodeT::ComponentType;
  PhRef<NodeT> _nodeRef;
  std::shared_ptr<CompT> _component;
  size_t _index = 0;

public:
  PhRemoveComponentCommand(NodeT *node, size_t componentIndex)
      : _nodeRef(node), _index(componentIndex) {
    if (!node)
      return;
    if (componentIndex < node->getAllComponents().size())
      _component = node->getComponentShared(componentIndex);
  }

  void execute() override {
    auto *node = _nodeRef.get();
    if (!node || !_component)
      return;
    // The command keeps _component alive, so plain removal is safe.
    node->removeComponent(_component.get());
  }

  void undo() override {
    auto *node = _nodeRef.get();
    if (!node || !_component)
      return;
    node->insertComponent(_component, _index);
  }

  std::string getName() const override { return "Remove Component"; }
};
