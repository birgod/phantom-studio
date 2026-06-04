#include "PhInstantiateNodePresetCommand.hpp"
#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"

PhInstantiateNodePresetCommand::PhInstantiateNodePresetCommand(
    PhNode3d *parent, std::string nodeName,
    std::shared_ptr<PhComponent3d> component, std::string label,
    size_t insertIndex)
    : _parentRef(parent), _nodeName(std::move(nodeName)),
      _label(std::move(label)), _component(std::move(component)),
      _insertIndex(insertIndex) {}

PhInstantiateNodePresetCommand::~PhInstantiateNodePresetCommand() = default;

void PhInstantiateNodePresetCommand::execute() {
  auto *parent = _parentRef.get();
  if (!parent)
    return;

  if (!_node) {
    _node = std::make_unique<PhNode3d>(_nodeName);
    _nodeRef = _node.get();
  }

  const size_t idx =
      _insertIndex == SIZE_MAX ? parent->getChildCount() : _insertIndex;
  auto *node = _node.release();
  parent->insertChild(node, idx);

  // Attach once the node is in the tree so scene/lifecycle hooks fire; the
  // component then stays attached across undo/redo.
  if (!_componentAttached && _component) {
    node->addComponent(_component);
    _componentAttached = true;
  }
}

void PhInstantiateNodePresetCommand::undo() {
  auto *node = _nodeRef.get();
  auto *parent = node ? node->getParent() : nullptr;
  if (!node || !parent)
    return;

  parent->removeChild(node);
  _node.reset(node); // command takes ownership back
}
