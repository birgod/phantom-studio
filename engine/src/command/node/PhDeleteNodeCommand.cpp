#include "command/node/PhDeleteNodeCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneNode.hpp"

PhDeleteNodeCommand::PhDeleteNodeCommand(PhSceneNode *node) {
  auto *parent = node ? node->parentNode() : nullptr;
  // One a model is made of is its file's, and would be back.
  if (!parent || node->hasFlag(PhNodeFlag::OfModel))
    return;
  _parentRef = PhRef<PhSceneNode>(parent);
  _nodeRef = PhRef<PhSceneNode>(node);
  for (size_t i = 0; i < parent->childCount(); ++i)
    if (parent->childNode(i) == node) {
      _childIndex = i;
      break;
    }
}

PhDeleteNodeCommand::~PhDeleteNodeCommand() = default;

// The parent's child of the node's id: what stopping play rebuilt it as.
PhSceneNode *PhDeleteNodeCommand::rebuiltNode() const {
  auto *parent = _parentRef.get();
  for (size_t i = 0; parent && i < parent->childCount(); ++i)
    if (auto *child = parent->childNode(i);
        child && child->id() == _nodeRef.id())
      return child;
  return nullptr;
}

// The node while it is in the scene. Other things than this command delete
// nodes -- closing the scene, a script -- so it is never held by pointer
// there. Stopping play rewinds the scene and may rebuild it as a new object
// under the same id, so that one is looked for under the parent.
PhSceneNode *PhDeleteNodeCommand::liveNode() const {
  if (auto *node = _nodeRef.get())
    return node;
  return rebuiltNode();
}

void PhDeleteNodeCommand::execute() {
  if (_savedNode)
    return;
  auto *node = liveNode();
  auto *parent = node ? node->parentNode() : nullptr;
  if (!parent)
    return;
  _savedNode = parent->takeChildNode(node);
}

void PhDeleteNodeCommand::undo() {
  auto *parent = _parentRef.get();
  if (!_savedNode || !parent)
    return;
  // Deleted during play, then play stopped: the rewind already brought it back
  // as a new object, and a second one under its id is not to be had.
  if (rebuiltNode())
    _savedNode.reset();
  else
    parent->insertChildNode(std::move(_savedNode), _childIndex);
}

PH_REGISTRATION {
  PhType<PhDeleteNodeCommand>("DeleteNodeCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Node")
      .base<PhCommand>()
      .constructor<PhSceneNode *>()
      .params({"node"});
}
