#include "command/node/PhCreateNodeCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneNode.hpp"

PhCreateNodeCommand::PhCreateNodeCommand(PhSceneNode *parent, std::string name,
                                         size_t insertIndex)
    : _parentRef(parent), _nodeName(std::move(name)),
      _insertIndex(insertIndex) {}

PhCreateNodeCommand::~PhCreateNodeCommand() = default;

void PhCreateNodeCommand::execute() {
  auto *parent = _parentRef.get();
  if (!parent)
    return;
  if (!_node && !_nodeRef.get()) {
    _node = parent->makeNode(_nodeName);
    _nodeRef = PhRef<PhSceneNode>(_node.get());
  }
  if (_node)
    parent->insertChildNode(std::move(_node), _insertIndex);
}

void PhCreateNodeCommand::undo() {
  auto *node = _nodeRef.get();
  auto *parent = node ? node->parentNode() : nullptr;
  if (!node || !parent)
    return;
  _node = parent->takeChildNode(node); // command takes ownership back
}

PH_REGISTRATION {
  PhType<PhCreateNodeCommand>("CreateNodeCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Node")
      .base_class<PhCommand>()
      .constructor<PhSceneNode *, std::string, size_t>()
      .params({"parent", "name", "insertIndex"})
      .defaults({static_cast<size_t>(SIZE_MAX)});
}
