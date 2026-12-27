#include "command/component/PhMoveComponentCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"

PhMoveComponentCommand::PhMoveComponentCommand(PhSceneNode *node, size_t from,
                                               size_t to)
    : _nodeRef(node), _from(from), _to(to) {
  if (node && from < node->componentCount())
    _component = node->nodeComponentShared(from);
  if (_component && _component->hasFlag(PhComponentFlag::OfModel))
    _component.reset();
}

void PhMoveComponentCommand::execute() {
  if (auto *node = _nodeRef.get(); node && _component)
    node->moveComponent(_component.get(), _to);
}

void PhMoveComponentCommand::undo() {
  if (auto *node = _nodeRef.get(); node && _component)
    node->moveComponent(_component.get(), _from);
}

PH_REGISTRATION {
  PhType<PhMoveComponentCommand>("MoveComponentCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhSceneNode *, size_t, size_t>()
      .params({"node", "from", "to"});
}
