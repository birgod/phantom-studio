#include "command/component/PhAddComponentCommand.hpp"

#include "scene/PhComponent.hpp"
#include "scene/PhSceneNode.hpp"

#include <ranges>
#include <utility>

PhAddComponentCommand::PhAddComponentCommand(
    PhSceneNode *node, std::shared_ptr<PhComponent> component, size_t index,
    bool withCompanions)
    : _nodeRef(node), _component(std::move(component)), _index(index),
      _withCompanions(withCompanions) {}

void PhAddComponentCommand::execute() {
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  node->insertNodeComponent(_component, _index);
  // Refused: nothing for others to go with.
  if (!_withCompanions || _component->ownerNode() != node)
    return;
  // Done again, the ones made the first time go back.
  if (std::exchange(_done, true)) {
    for (const auto &companion : _companions)
      node->insertNodeComponent(companion, SIZE_MAX);
    return;
  }
  _companions = node->createCompanions(*_component);
  _component->onMadeNew();
  for (const auto &companion : _companions)
    companion->onMadeNew();
}

void PhAddComponentCommand::undo() {
  // The command keeps them alive, so plain removal is safe.
  auto *node = _nodeRef.get();
  if (!node || !_component)
    return;
  for (const auto &companion : std::views::reverse(_companions))
    node->removeComponent(companion.get());
  node->removeComponent(_component.get());
}
