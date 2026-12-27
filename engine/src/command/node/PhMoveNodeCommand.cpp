#include "command/node/PhMoveNodeCommand.hpp"

#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "scene/PhSceneNode.hpp"

namespace {
PhVariant getProp(PhSceneNode *n, std::string_view name) {
  if (auto *t = n->typeInfo()) {
    void *o = n;
    if (auto *p = t->resolveProperty(name, o, &o))
      return p->getValue(o);
  }
  return {};
}

void setProp(PhSceneNode *n, std::string_view name, const PhVariant &v) {
  if (!v.isValid())
    return;
  if (auto *t = n->typeInfo()) {
    void *o = n;
    if (auto *p = t->resolveProperty(name, o, &o); p && !p->isReadOnly())
      p->setValue(o, v);
  }
}
} // namespace

PhMoveNodeCommand::PhMoveNodeCommand(PhSceneNode *node, PhSceneNode *newParent,
                                     size_t newIndex)
    : _nodeRef(node), _newParentRef(newParent), _newIndex(newIndex) {
  if (!node)
    return;
  // One a model is made of stays where its file has it.
  if (node->hasFlag(PhNodeFlag::OfModel)) {
    _nodeRef.reset();
    return;
  }
  if (auto *oldParent = node->parentNode()) {
    _oldParentRef = PhRef<PhSceneNode>(oldParent);
    for (size_t i = 0; i < oldParent->childCount(); ++i)
      if (oldParent->childNode(i) == node) {
        _oldIndex = i;
        break;
      }
  }
  _oldPos = getProp(node, "position");
  _oldRot = getProp(node, "rotation");
  _oldScale = getProp(node, "scale");
}

void PhMoveNodeCommand::execute() {
  auto *node = _nodeRef.get();
  auto *newParent = _newParentRef.get();
  if (node && newParent)
    node->moveKeepingPlace(*newParent, _newIndex);
}

void PhMoveNodeCommand::undo() {
  auto *node = _nodeRef.get();
  auto *oldParent = _oldParentRef.get();
  if (!node || !oldParent)
    return;
  node->moveNodeTo(*oldParent, _oldIndex);
  setProp(node, "position", _oldPos);
  setProp(node, "rotation", _oldRot);
  setProp(node, "scale", _oldScale);
}

PH_REGISTRATION {
  PhType<PhMoveNodeCommand>("MoveNodeCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Node")
      .base<PhCommand>()
      .constructor<PhSceneNode *, PhSceneNode *, size_t>()
      .params({"node", "newParent", "newIndex"});
}
