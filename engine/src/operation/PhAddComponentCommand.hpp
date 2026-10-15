#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstdint>
#include <memory>
#include <string>

// Attaches a component to a node, at `index` among its components (past the
// end appends). The component type is taken from the node's ComponentType
// alias so 2D and 3D share one implementation.
template <typename NodeT> class PhAddComponentCommand : public PhCommand {
  using CompT = typename NodeT::ComponentType;
  PhRef<NodeT> _nodeRef;
  std::shared_ptr<CompT> _component;
  size_t _index = SIZE_MAX;

public:
  PhAddComponentCommand(NodeT *node, std::shared_ptr<CompT> component,
                        size_t index = SIZE_MAX)
      : _nodeRef(node), _component(std::move(component)), _index(index) {}

  void execute() override {
    auto *node = _nodeRef.get();
    if (!node || !_component)
      return;
    node->insertComponent(_component, _index);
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
