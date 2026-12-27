#include "scene/PhComponentEdits.hpp"

#include "command/PhCommandServer.hpp"
#include "command/component/PhAddComponentCommand.hpp"
#include "command/component/PhRemoveComponentCommand.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhComponentClipboard.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"

#include <memory>
#include <optional>

namespace {

struct Drop {
  PhComponent *component = nullptr;
  PhSceneNode *source = nullptr;
  PhSceneNode *target = nullptr;
};

std::vector<const PhTypeInfo *> presentTypes(const PhSceneNode &node) {
  std::vector<const PhTypeInfo *> present;
  for (auto *component : node.nodeComponents())
    if (component)
      present.push_back(component->typeInfo());
  return present;
}

std::string refusal(const Drop &drop, bool copy) {
  auto *component = drop.component;
  if (!drop.target->acceptsComponent(*component))
    return "A component goes onto a node of its own kind";
  if (component->hasFlag(PhComponentFlag::EditorOnly))
    return "The editor's own components stay where they are";
  if (!copy && component->hasFlag(PhComponentFlag::OfModel))
    return "It is part of the model, and stays there";
  if (!copy && drop.source == drop.target)
    return "It is already on that node";
  if (drop.target->isLockedInHierarchy())
    return "The node is locked";
  if (!copy && component->isLockedInHierarchy())
    return "The component is locked";
  if (const std::string conflict = drop.target->componentConflict(*component);
      !conflict.empty())
    return "The node already has a " + conflict;
  if (const std::string missing = phComponentMissingRequirement(
          component->typeInfo(), presentTypes(*drop.target));
      !missing.empty())
    return "It needs a " + missing + " on the node";
  return {};
}

std::string drop(PhCommandServer *commands, const Drop &drop, bool copy) {
  std::shared_ptr<PhComponent> moved;
  if (copy) {
    moved = phPasteComponent(phCopyComponent(*drop.component));
    if (!moved)
      return {};
  } else {
    const size_t index = drop.source->getComponentIndex(drop.component);
    moved = drop.source->nodeComponentShared(index);
    PhCommandGroupScope group(commands, 2, "Move Component");
    if (commands) {
      commands->execute(
          std::make_unique<PhRemoveComponentCommand>(drop.source, index));
      commands->execute(
          std::make_unique<PhAddComponentCommand>(drop.target, moved));
    } else {
      drop.source->removeComponent(moved.get());
      drop.target->insertNodeComponent(moved, SIZE_MAX);
    }
    return moved->id();
  }
  if (commands)
    commands->execute(
        std::make_unique<PhAddComponentCommand>(drop.target, moved));
  else
    drop.target->insertNodeComponent(moved, SIZE_MAX);
  return moved->id();
}

// The drop, or the reason there is none.
std::optional<Drop> findDrop(PhScene &scene, const std::string &componentId,
                             const std::string &nodeId, std::string *refused) {
  auto *component =
      dynamic_cast<PhComponent *>(scene.findObjectByIdString(componentId));
  auto *target =
      dynamic_cast<PhSceneNode *>(scene.findObjectByIdString(nodeId));
  if (component && target && component->ownerNode())
    return Drop{component, component->ownerNode(), target};
  if (refused)
    *refused = component ? "A component goes onto a node of its own kind"
                         : "No such component";
  return std::nullopt;
}

} // namespace

std::string phComponentDropRefusal(PhScene &scene,
                                   const std::string &componentId,
                                   const std::string &nodeId, bool copy) {
  std::string refused;
  auto found = findDrop(scene, componentId, nodeId, &refused);
  return found ? refusal(*found, copy) : refused;
}

std::string phDropComponentOnNode(PhScene &scene, PhCommandServer *commands,
                                  const std::string &componentId,
                                  const std::string &nodeId, bool copy) {
  auto found = findDrop(scene, componentId, nodeId, nullptr);
  if (!found || !refusal(*found, copy).empty())
    return {};
  return drop(commands, *found, copy);
}
