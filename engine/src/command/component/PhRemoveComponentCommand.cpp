#include "command/component/PhRemoveComponentCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"

PhRemoveComponentCommand::PhRemoveComponentCommand(PhSceneNode *node,
                                                   size_t componentIndex)
    : _nodeRef(node), _index(componentIndex) {
  if (node && componentIndex < node->componentCount())
    _component = node->nodeComponentShared(componentIndex);
  // What a model made there is its file's, and would be back.
  if (_component && _component->hasFlag(PhComponentFlag::OfModel))
    _component.reset();
}

void PhRemoveComponentCommand::execute() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  // The command keeps _component alive, so plain removal is safe.
  node->removeComponent(_component.get());
}

void PhRemoveComponentCommand::undo() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  node->insertNodeComponent(_component, _index);
}

PH_REGISTRATION {
  PhType<PhRemoveComponentCommand>("RemoveComponentCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhSceneNode *, size_t>()
      .params({"node", "componentIndex"});
}
