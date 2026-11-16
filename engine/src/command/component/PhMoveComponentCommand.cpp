#include "command/component/PhMoveComponentCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhNodeComponent.hpp"
#include "scene/PhSceneNode.hpp"

PhMoveComponentCommand::PhMoveComponentCommand(PhSceneNode *node, size_t from,
                                               size_t to)
    : _nodeRef(node), _from(from), _to(to) {
  if (node && from < node->getComponentCount())
    _component = node->nodeComponentShared(from);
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
      .type_meta(PhMeta::Category, "Component")
      .base_class<PhCommand>()
      .constructor<PhSceneNode *, size_t, size_t>()
      .params({"node", "from", "to"});
}
