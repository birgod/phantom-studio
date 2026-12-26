#include "command/component/PhDetachPrefabCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/prefab/PhPrefabUse.hpp"

PhDetachPrefabCommand::PhDetachPrefabCommand(PhSceneNode *node) : _node(node) {
  if (!node)
    return;
  for (size_t i = 0; i < node->componentCount(); ++i)
    if (auto component = node->nodeComponentShared(i);
        component && (PhPrefabUse::of(*component) ||
                      dynamic_cast<PhPartHolder *>(component.get()))) {
      _isModel = !PhPrefabUse::of(*component);
      _component = std::move(component);
      _index = i;
      break;
    }
}

void PhDetachPrefabCommand::execute() {
  PhSceneNode *node = _node.get();
  if (!node || !_component)
    return;
  if (_isModel)
    dynamic_cast<PhPartHolder &>(*_component).letPartGo();
  else
    PhPrefabUse::of(*_component)->letGo();
  node->removeComponent(_component.get());
}

void PhDetachPrefabCommand::undo() {
  PhSceneNode *node = _node.get();
  if (!node || !_component)
    return;
  node->insertNodeComponent(_component, _index);
  if (_isModel)
    dynamic_cast<PhPartHolder &>(*_component).takePartBack();
  else
    PhPrefabUse::of(*_component)->takeBack();
}

PH_REGISTRATION {
  PhType<PhDetachPrefabCommand>("DetachPrefabCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhSceneNode *>()
      .params({"node"})
      .typeMeta(PhMeta::Description,
                "Makes what a prefab, or a model used as one part, shows nodes "
                "as any, which no longer follow its file.");
}
