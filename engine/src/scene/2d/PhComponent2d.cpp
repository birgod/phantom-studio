#include "PhComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"

struct PhComponent2d::Impl {
  PhNode2d *node = nullptr;
  uint32_t flags = 0;
};

PhComponent2d::PhComponent2d() : _impl(std::make_unique<Impl>()) {}
PhComponent2d::~PhComponent2d() = default;

PhNode2d *PhComponent2d::getNode() const { return _impl->node; }
void PhComponent2d::setNode(PhNode2d *node) { _impl->node = node; }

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

PH_REGISTRATION {
  PhType<PhComponent2d>("Component2d")
      .module("Scene2d")
      // See PhComponent3d: a scripted component is one of these with a script
      // in its slot.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "2D")
      .script_host_for("Component2d")
      .base_class<PhSceneObject>()
      .readonly_property("node", &PhComponent2d::getNode)
      .method("getNode", &PhComponent2d::getNode);
}
