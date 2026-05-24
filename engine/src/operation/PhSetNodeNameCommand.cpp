#include "PhSetNodeNameCommand.hpp"
#include "PhNode3d.hpp"

PhSetNodeNameCommand::PhSetNodeNameCommand(PhNode3d *node, std::string newName)
    : _nodeRef(node), _newName(std::move(newName)) {
  if (node)
    _oldName = node->getName();
}

void PhSetNodeNameCommand::execute() {
  if (auto *node = _nodeRef.get())
    node->setName(_newName);
}

void PhSetNodeNameCommand::undo() {
  if (auto *node = _nodeRef.get())
    node->setName(_oldName);
}

bool PhSetNodeNameCommand::canMerge(const PhCommand *other) const {
  auto *o = dynamic_cast<const PhSetNodeNameCommand *>(other);
  return o && o->_nodeRef.get() == _nodeRef.get();
}

void PhSetNodeNameCommand::mergeWith(PhCommand *other) {
  if (auto *o = dynamic_cast<PhSetNodeNameCommand *>(other))
    _newName = o->_newName;
}
