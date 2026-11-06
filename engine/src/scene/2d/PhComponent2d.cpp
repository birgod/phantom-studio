#include "PhComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"

struct PhComponent2d::Impl {
  PhNode2d *node = nullptr;
  uint32_t flags = 0;
  // What onActiveInHierarchyChanged last said.
  bool told = true;
};

PhComponent2d::PhComponent2d() : _impl(std::make_unique<Impl>()) {}
PhComponent2d::~PhComponent2d() = default;

PhNode2d *PhComponent2d::getNode() const { return _impl->node; }
void PhComponent2d::setNode(PhNode2d *node) {
  _impl->node = node;
  // Its node's scene's, as the node is; kept when it leaves.
  if (PhScene *scene = node ? node->getScene() : nullptr)
    setAffinity(scene);
}

bool PhComponent2d::isLockedInHierarchy() const {
  if (isLocked())
    return true;
  return _impl->node && _impl->node->isLockedInHierarchy();
}

void PhComponent2d::setFlag(PhComponentFlag flag, bool enabled) {
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
}

bool PhComponent2d::hasFlag(PhComponentFlag flag) const {
  return _impl->flags & static_cast<uint32_t>(flag);
}

void PhComponent2d::noteActivity(bool nodeActive) {
  const bool active = nodeActive && isEnabled();
  if (active == _impl->told)
    return;
  _impl->told = active;
  onActiveInHierarchyChanged(active);
}

void PhComponent2d::onEnabledChanged(bool) {
  auto *node = _impl->node;
  if (!node)
    return;
  noteActivity(node->isActiveInHierarchy());
  // It may be one that decides which children are shown.
  for (size_t i = 0; i < node->getChildCount(); ++i)
    node->getChild(i)->refreshActivity();
}

PH_REGISTRATION {
  PhType<PhComponent2d>("Component2d")
      .module("Scene2d")
      // See PhComponent3d: a scripted component is one of these with a script
      // in its slot.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "2D")
      .scriptable()
      .base_class<PhSceneObject>()
      .readonly_property("node", &PhComponent2d::getNode)
      .method("getNode", &PhComponent2d::getNode);
}
