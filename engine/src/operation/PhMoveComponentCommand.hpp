#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include <cstddef>
#include <memory>
#include <string>

// Moves a node's component from one place among its components to another.
// The component stays attached throughout, so nothing it runs is restarted.
template <typename NodeT> class PhMoveComponentCommand : public PhCommand {
  using CompT = typename NodeT::ComponentType;
  PhRef<NodeT> _nodeRef;
  std::shared_ptr<CompT> _component;
  size_t _from = 0;
  size_t _to = 0;

public:
  PhMoveComponentCommand(NodeT *node, size_t from, size_t to)
      : _nodeRef(node), _from(from), _to(to) {
    if (node && from < node->getComponentCount())
      _component = node->getComponentShared(from);
  }

  void execute() override {
    if (auto *node = _nodeRef.get(); node && _component)
      node->moveComponent(_component.get(), _to);
  }

  void undo() override {
    if (auto *node = _nodeRef.get(); node && _component)
      node->moveComponent(_component.get(), _from);
  }

  std::string getName() const override { return "Move Component"; }
};
