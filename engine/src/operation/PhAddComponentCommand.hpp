#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <memory>
#include <string>

// Attaches a component to a node. The component type is taken from the node's
// ComponentType alias so 2D and 3D share one implementation.
template <typename NodeT> class PhAddComponentCommand : public PhCommand {
  using CompT = typename NodeT::ComponentType;
  PhRef<NodeT> _nodeRef;
  std::shared_ptr<CompT> _component;

public:
  PhAddComponentCommand(NodeT *node, std::shared_ptr<CompT> component)
      : _nodeRef(node), _component(std::move(component)) {}

  void execute() override {
    auto *node = _nodeRef.get();
    if (!node || !_component)
      return;
    node->addComponent(_component);
  }

  void undo() override {
    auto *node = _nodeRef.get();
    if (!node || !_component)
      return;
    // The command keeps _component alive, so plain removal is safe.
    node->removeComponent(_component.get());
  }

  std::string getName() const override { return "Add Component"; }
};
