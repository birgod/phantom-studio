#include "command/component/PhAddComponentByTypeCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhNodeComponent.hpp"
#include "scene/PhSceneNode.hpp"

PhAddComponentByTypeCommand::PhAddComponentByTypeCommand(PhSceneNode *node,
                                                         std::string typeName)
    : _nodeRef(node), _typeName(std::move(typeName)) {}

void PhAddComponentByTypeCommand::execute() {
  PhSceneNode *node = _nodeRef.get();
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
    // this node's kind does not become one by being asked for.
    _component = std::dynamic_pointer_cast<PhNodeComponent>(
        std::static_pointer_cast<PhObject>(instance));
    if (!_component || !node->acceptsComponent(*_component)) {
      _component.reset();
      return;
    }
  }
  node->insertNodeComponent(_component, SIZE_MAX);
}

void PhAddComponentByTypeCommand::undo() {
  PhSceneNode *node = _nodeRef.get();
  if (node && _component)
    node->removeComponent(_component.get());
}

PH_REGISTRATION {
  PhType<PhAddComponentByTypeCommand>("AddComponentCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Component")
      .base_class<PhCommand>()
      .constructor<PhSceneNode *, std::string>()
      .params({"node", "componentType"});
}
