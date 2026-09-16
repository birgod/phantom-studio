#pragma once

#include "PhCommand.hpp"
#include "PhRef.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <memory>
#include <string>

// Adds a component named by its reflected type to a node.
//
// The component is made here rather than handed in, because a caller reaching
// the command through reflection has no way to hold one: an instance it
// created would belong to nobody and be gone before the command ran.
template <typename NodeT, typename ComponentT>
class PhAddComponentByTypeCommand : public PhCommand {
  PhRef<NodeT> _nodeRef;
  std::string _typeName;
  std::shared_ptr<ComponentT> _component;

public:
  PhAddComponentByTypeCommand(NodeT *node, std::string typeName)
      : _nodeRef(node), _typeName(std::move(typeName)) {}

  void execute() override {
    NodeT *node = _nodeRef.get();
    if (!node)
      return;
    if (!_component) {
      PhTypeInfo *type = PhTypeRegistry::getTypeByName(_typeName);
      if (!type)
        return;
      PhVariant created = type->create();
      auto instance = created.getObjectRef();
      if (!instance)
        return;
      // The type is what the caller named; a type that is not a component of
      // this scene kind does not become one by being asked for.
      _component = std::dynamic_pointer_cast<ComponentT>(
          std::static_pointer_cast<PhObject>(instance));
      if (!_component)
        return;
    }
    node->addComponent(_component);
  }

  void undo() override {
    NodeT *node = _nodeRef.get();
    if (node && _component)
      node->removeComponent(_component.get());
  }

  std::string getName() const override { return "Add " + _typeName; }
};
