#include "PhComponentEdits.hpp"
#include "PhAddComponentCommand.hpp"
#include "PhCommandServer.hpp"
#include "PhComponent3d.hpp"
#include "PhComponentClipboard.hpp"
#include "PhComponentRules.hpp"
#include "PhLayer.hpp"
#include "PhLayerComponent.hpp"
#include "PhNode3d.hpp"
#include "PhRemoveComponentCommand.hpp"
#include "PhScene.hpp"
#include "PhTypeInfo.hpp"
#include <memory>

namespace {

template <typename NodeT> struct Drop {
  using ComponentT = typename NodeT::ComponentType;
  ComponentT *component = nullptr;
  NodeT *source = nullptr;
  NodeT *target = nullptr;
};

template <typename NodeT>
std::string refusal(const Drop<NodeT> &drop, bool copy) {
  auto *component = drop.component;
  if (component->hasFlag(PhComponentFlag::EditorOnly))
    return "The editor's own components stay where they are";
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
          component->getTypeInfo(), phPresentComponentTypes(*drop.target));
      !missing.empty())
    return "It needs a " + missing + " on the node";
  return {};
}

template <typename NodeT>
std::string drop(PhCommandServer *commands, const Drop<NodeT> &drop,
                 bool copy) {
  using ComponentT = typename NodeT::ComponentType;
  std::shared_ptr<ComponentT> moved;
  if (copy) {
    const std::string text = phCopyComponent(*drop.component);
    if constexpr (std::is_same_v<NodeT, PhLayer>)
      moved = phPasteLayerComponent(text);
    else
      moved = phPasteComponent3d(text);
    if (!moved)
      return {};
  } else {
    const size_t index = drop.source->getComponentIndex(drop.component);
    moved = drop.source->getComponentShared(index);
    PhCommandGroupScope group(commands, 2, "Move Component");
    if (commands) {
      commands->execute(std::make_unique<PhRemoveComponentCommand<NodeT>>(
          drop.source, index));
      commands->execute(
          std::make_unique<PhAddComponentCommand<NodeT>>(drop.target, moved));
    } else {
      drop.source->removeComponent(moved.get());
      drop.target->addComponent(moved);
    }
    return moved->getId();
  }
  if (commands)
    commands->execute(
        std::make_unique<PhAddComponentCommand<NodeT>>(drop.target, moved));
  else
    drop.target->addComponent(moved);
  return moved->getId();
}

// Either kind, or the reason it is neither.
template <typename Fn>
std::string withDrop(PhScene &scene, const std::string &componentId,
                     const std::string &nodeId, Fn &&fn, std::string *refused) {
  PhObject *component = scene.findObjectByIdString(componentId);
  PhObject *node = scene.findObjectByIdString(nodeId);
  if (auto *c3 = dynamic_cast<PhComponent3d *>(component)) {
    auto *target = dynamic_cast<PhNode3d *>(node);
    if (target && c3->getNode())
      return fn(Drop<PhNode3d>{c3, c3->getNode(), target});
  } else if (auto *c2 = dynamic_cast<PhLayerComponent *>(component)) {
    auto *target = dynamic_cast<PhLayer *>(node);
    if (target && c2->getLayer())
      return fn(Drop<PhLayer>{c2, c2->getLayer(), target});
  }
  if (refused)
    *refused = component ? "A component goes onto a node of its own kind"
                         : "No such component";
  return {};
}

} // namespace

std::string phComponentDropRefusal(PhScene &scene,
                                   const std::string &componentId,
                                   const std::string &nodeId, bool copy) {
  std::string refused;
  std::string answer = withDrop(
      scene, componentId, nodeId,
      [copy](const auto &d) { return refusal(d, copy); }, &refused);
  return refused.empty() ? answer : refused;
}

std::string phDropComponentOnNode(PhScene &scene, PhCommandServer *commands,
                                  const std::string &componentId,
                                  const std::string &nodeId, bool copy) {
  return withDrop(
      scene, componentId, nodeId,
      [commands, copy](const auto &d) -> std::string {
        if (!refusal(d, copy).empty())
          return {};
        return drop(commands, d, copy);
      },
      nullptr);
}
