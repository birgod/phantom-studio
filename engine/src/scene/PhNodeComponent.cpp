#include "scene/PhNodeComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneNode.hpp"

struct PhNodeComponent::Impl {
  PhSceneNode *node = nullptr;
  uint32_t flags = 0;
  // What onActiveInHierarchyChanged last said.
  bool told = true;
};

PhNodeComponent::PhNodeComponent() : _impl(std::make_unique<Impl>()) {}

PhNodeComponent::~PhNodeComponent() {
  // A node lets go of its components before it goes; one still held here is
  // being destroyed by something else, and the node must not keep it.
  if (auto *node = _impl->node)
    node->removeComponent(this);
}

PhSceneNode *PhNodeComponent::ownerNode() const { return _impl->node; }

void PhNodeComponent::setOwnerNode(PhSceneNode *node) {
  if (_impl->node == node)
    return;
  _impl->node = node;
  // Its node's scene's, as the node is; kept when it leaves.
  if (PhScene *scene = node ? node->getScene() : nullptr)
    setAffinity(scene);
  onOwnerChanged();
}

bool PhNodeComponent::isLockedInHierarchy() const {
  return isLocked() || (_impl->node && _impl->node->isLockedInHierarchy());
}

void PhNodeComponent::setFlag(PhComponentFlag flag, bool enabled) {
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
}

bool PhNodeComponent::hasFlag(PhComponentFlag flag) const {
  return _impl->flags & static_cast<uint32_t>(flag);
}

void PhNodeComponent::noteActivity(bool nodeActive) {
  const bool active = nodeActive && isEnabled();
  if (active == _impl->told)
    return;
  _impl->told = active;
  onActiveInHierarchyChanged(active);
}

void PhNodeComponent::onEnabledChanged(bool) {
  auto *node = _impl->node;
  if (!node)
    return;
  noteActivity(node->isActiveInHierarchy());
  if (choosesChildren())
    for (size_t i = 0; i < node->getChildCount(); ++i)
      node->childNode(i)->refreshActivity();
}

PH_REGISTRATION {
  PhType<PhNodeComponent>("NodeComponent")
      .module("Scene")
      .base_class<PhSceneObject>();
}
