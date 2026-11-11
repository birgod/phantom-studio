#include "PhComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"

PhComponent2d::PhComponent2d() = default;
PhComponent2d::~PhComponent2d() = default;

PhNode2d *PhComponent2d::getNode() const {
  return static_cast<PhNode2d *>(ownerNode());
}

void PhComponent2d::onOwnerChanged() { notifyPropertyChanged("node"); }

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
      .base_class<PhNodeComponent>()
      .readonly_property("node", &PhComponent2d::getNode)
      .method("getNode", &PhComponent2d::getNode);
}
