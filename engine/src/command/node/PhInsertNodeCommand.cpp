#include "command/node/PhInsertNodeCommand.hpp"

#include "scene/PhSceneNode.hpp"

PhInsertNodeCommand::PhInsertNodeCommand(PhSceneNode *parent,
                                         std::unique_ptr<PhSceneNode> node,
                                         std::string label, size_t insertIndex)
    : _parentRef(parent), _insertIndex(insertIndex), _node(std::move(node)),
      _label(std::move(label)) {
  _nodeRef = PhRef<PhSceneNode>(_node.get());
}

PhInsertNodeCommand::~PhInsertNodeCommand() = default;

// The parent's child of the node's id: stopping play rewinds the scene and may
// rebuild the node as a new object under the same id.
PhSceneNode *PhInsertNodeCommand::rebuiltNode() const {
  auto *parent = _parentRef.get();
  for (size_t i = 0; parent && i < parent->getChildCount(); ++i)
    if (auto *child = parent->childNode(i);
        child && child->getId() == _nodeRef.getId())
      return child;
  return nullptr;
}

void PhInsertNodeCommand::execute() {
  auto *parent = _parentRef.get();
  if (!parent || !_node)
    return;
  // Undone during play, then play stopped: the rewind already brought it back
  // as a new object, and a second one under its id is not to be had.
  if (rebuiltNode()) {
    _node.reset();
    return;
  }
  parent->insertChildNode(std::move(_node), _insertIndex);
}

void PhInsertNodeCommand::undo() {
  if (_node)
    return;
  auto *node = _nodeRef.get();
  if (!node)
    node = rebuiltNode();
  auto *parent = node ? node->parentNode() : nullptr;
  if (!node || !parent)
    return;
  _node = parent->takeChildNode(node); // command takes ownership back
}
