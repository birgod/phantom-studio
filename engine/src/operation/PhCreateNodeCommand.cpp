#include "PhCreateNodeCommand.hpp"
#include "PhNode3d.hpp"

PhCreateNodeCommand::PhCreateNodeCommand(PhNode3d *parent, std::string name,
                                         size_t insertIndex)
    : _parentRef(parent), _name(std::move(name)), _insertIndex(insertIndex) {}

PhCreateNodeCommand::~PhCreateNodeCommand() {
  // If we still own the node (undo was called last), delete it
}

void PhCreateNodeCommand::execute() {
  auto *parent = _parentRef.get();
  if (!parent)
    return;

  if (!_node) {
    _node = std::make_unique<PhNode3d>(_name);
    _nodeRef = _node.get();
  }

  const size_t idx =
      _insertIndex == SIZE_MAX ? parent->getChildCount() : _insertIndex;
  parent->insertChild(_node.release(), idx);
}

void PhCreateNodeCommand::undo() {
  auto *node = _nodeRef.get();
  auto *parent = node ? node->getParent() : nullptr;
  if (!node || !parent)
    return;

  parent->removeChild(node);
  _node.reset(node); // command takes ownership back
}
