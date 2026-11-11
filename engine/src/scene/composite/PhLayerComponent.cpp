#include "PhLayerComponent.hpp"
#include "PhLayer.hpp"
#include "PhReflection.hpp"

struct PhLayerComponent::Impl {
  PhLayer *node = nullptr;
  uint32_t flags = 0;
  // What onActiveInHierarchyChanged last said.
  bool told = true;
};

PhLayerComponent::PhLayerComponent() : _impl(std::make_unique<Impl>()) {}
PhLayerComponent::~PhLayerComponent() = default;

PhLayer *PhLayerComponent::getLayer() const { return _impl->node; }
void PhLayerComponent::setLayer(PhLayer *node) {
  _impl->node = node;
  // Its node's scene's, as the node is; kept when it leaves.
  if (PhScene *scene = node ? node->getScene() : nullptr)
    setAffinity(scene);
}

bool PhLayerComponent::isLockedInHierarchy() const {
  if (isLocked())
    return true;
  return _impl->node && _impl->node->isLockedInHierarchy();
}

void PhLayerComponent::setFlag(PhComponentFlag flag, bool enabled) {
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
}

bool PhLayerComponent::hasFlag(PhComponentFlag flag) const {
  return _impl->flags & static_cast<uint32_t>(flag);
}

void PhLayerComponent::noteActivity(bool nodeActive) {
  const bool active = nodeActive && isEnabled();
  if (active == _impl->told)
    return;
  _impl->told = active;
  onActiveInHierarchyChanged(active);
}

void PhLayerComponent::onEnabledChanged(bool) {
  auto *node = _impl->node;
  if (!node)
    return;
  noteActivity(node->isActiveInHierarchy());
  // It may be one that decides which children are shown.
  for (size_t i = 0; i < node->getChildCount(); ++i)
    node->getChild(i)->refreshActivity();
}

PH_REGISTRATION {
  PhType<PhLayerComponent>("LayerComponent")
      .module("SceneComposite")
      // See PhComponent3d: a scripted component is one of these with a script
      // in its slot.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "Composite")
      .scriptable()
      .base_class<PhSceneObject>()
      .readonly_property("layer", &PhLayerComponent::getLayer)
      .method("getLayer", &PhLayerComponent::getLayer);
}
