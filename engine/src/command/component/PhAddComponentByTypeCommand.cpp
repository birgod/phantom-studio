#include "command/component/PhAddComponentByTypeCommand.hpp"

#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"

PhAddComponentByTypeCommand::PhAddComponentByTypeCommand(PhSceneNode *node,
                                                         std::string typeName)
    : _nodeRef(node), _typeName(std::move(typeName)) {}

void PhAddComponentByTypeCommand::execute() {
  PhSceneNode *node = _nodeRef.get();
  if (!node)
    return;
  if (!_component) {
    PhTypeInfo *type = PhTypeRegistry::findType(_typeName);
    if (!type)
      return;
    // One of a plugin running that the project does not use. Only the first
    // time: undone and done again, the component made then goes back.
    if (!PhTypeRegistry::isOffered(type)) {
      PH_LOG_WARN("{} is {}'s, which this project does not use -- turn it on "
                  "in Settings > Plugins",
                  _typeName, type->owner());
      return;
    }
    PhVariant created = type->create();
    auto instance = created.objectRef();
    if (!instance)
      return;
    // The type is what the caller named; a type that is not a component of
    // this node's kind does not become one by being asked for.
    _component = std::dynamic_pointer_cast<PhComponent>(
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
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhSceneNode *, std::string>()
      .params({"node", "componentType"});
}
