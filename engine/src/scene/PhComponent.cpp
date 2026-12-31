#include "scene/PhComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhTreeChanges.hpp"

struct PhComponent::Impl {
  PhSceneNode *node = nullptr;
  uint32_t flags = 0;
  // What onActiveInHierarchyChanged last said.
  bool told = true;
};

PhComponent::PhComponent() : _impl(std::make_unique<Impl>()) {}

PhComponent::~PhComponent() {
  // A node lets go of its components before it goes; one still held here is
  // being destroyed by something else, and the node must not keep it.
  if (auto *node = _impl->node)
    node->removeComponent(this);
}

PhSceneNode *PhComponent::ownerNode() const { return _impl->node; }

void PhComponent::setOwnerNode(PhSceneNode *node) {
  if (_impl->node == node)
    return;
  _impl->node = node;
  // Its node's scene's, as the node is; kept when it leaves.
  if (PhScene *scene = node ? node->scene() : nullptr)
    setAffinity(scene);
  onOwnerChanged();
}

bool PhComponent::isLockedInHierarchy() const {
  return isLocked() || (_impl->node && _impl->node->isLockedInHierarchy());
}

void PhComponent::setFlag(PhComponentFlag flag, bool enabled) {
  const uint32_t before = _impl->flags;
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
  if (_impl->flags != before)
    onStateChanged();
}

void PhComponent::onStateChanged() {
  if (PhScene *scene = _impl->node ? _impl->node->scene() : nullptr)
    scene->stateChanges().add(*_impl->node);
}

void PhComponent::onScriptGiven() {
  PhNode::onScriptGiven();
  if (PhScene *scene = _impl->node ? _impl->node->scene() : nullptr)
    scene->treeChanges().add(*_impl->node);
}

void PhComponent::onPropertyChanged(std::string_view property,
                                    std::string_view above) {
  if (_impl->node)
    _impl->node->onComponentChanged(property, above);
}

bool PhComponent::hasFlag(PhComponentFlag flag) const {
  return _impl->flags & static_cast<uint32_t>(flag);
}

void PhComponent::noteActivity(bool nodeActive) {
  const bool active = nodeActive && isEnabled();
  if (active == _impl->told)
    return;
  _impl->told = active;
  onActiveInHierarchyChanged(active);
}

void PhComponent::onEnabledChanged(bool) {
  auto *node = _impl->node;
  if (!node)
    return;
  noteActivity(node->isActiveInHierarchy());
  if (choosesChildren())
    for (size_t i = 0; i < node->childCount(); ++i)
      node->childNode(i)->refreshActivity();
}

PH_REGISTRATION {
  PhType<PhComponent>("Component").module("Scene").base<PhNode>();
}

PH_REGISTRATION {
  PhEnum<PhComponentFlag>("ComponentFlag")
      .module("Scene")
      .flags()
      .value("EditorOnly", PhComponentFlag::EditorOnly)
      .value("OfModel", PhComponentFlag::OfModel)
      .value("Hidden", PhComponentFlag::Hidden);
}
