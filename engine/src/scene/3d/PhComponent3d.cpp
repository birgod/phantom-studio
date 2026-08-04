#include "PhComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"

struct PhComponent3d::Impl {
  PhNode3d *node = nullptr;
  uint32_t flags = 0;
};

PhComponent3d::PhComponent3d() : _impl(std::make_unique<Impl>()) {}

PhComponent3d::~PhComponent3d() {
  if (_impl->node) {
    _impl->node->removeComponent(this);
  }
}

PhNode3d *PhComponent3d::getNode() const { return _impl->node; }

void PhComponent3d::setNode(PhNode3d *node) {
  if (_impl->node == node) {
    return;
  }
  _impl->node = node;
  notifyPropertyChanged("node");
}

bool PhComponent3d::isLockedInHierarchy() const {
  if (isLocked())
    return true;
  return _impl->node && _impl->node->isLockedInHierarchy();
}

void PhComponent3d::setFlag(PhComponentFlag flag, bool enabled) {
  if (enabled)
    _impl->flags |= static_cast<uint32_t>(flag);
  else
    _impl->flags &= ~static_cast<uint32_t>(flag);
}

bool PhComponent3d::hasFlag(PhComponentFlag flag) const {
  return _impl->flags & static_cast<uint32_t>(flag);
}

PhTransformf &PhComponent3d::transform() {
  static thread_local PhTransformf dummy;
  if (!_impl->node) {
    return dummy;
  }
  return _impl->node->transform();
}

const PhTransformf &PhComponent3d::transform() const {
  static thread_local PhTransformf dummy;
  if (!_impl->node) {
    return dummy;
  }
  return _impl->node->transform();
}

PH_REGISTRATION {
  PhType<PhComponent3d>("Component3d")
      .module("Scene3d")
      // A scripted component is a PhComponent3d with a script in its slot --
      // there is no separate class to be. The constructor is what a script
      // class needs: creating one by name creates this and attaches the
      // script to it.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .type_meta(PhMeta::NodePreset, "Script")
      .type_meta(PhMeta::PresetCategory, "3D")
      .script_host_for("Component3d")
      .base_class<PhSceneObject>()
      .readonly_property("node", &PhComponent3d::getNode)
      .method("getNode", &PhComponent3d::getNode);
}
