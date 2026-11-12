#include "PhComponent2d.hpp"
#include "PhNode2d.hpp"
#include "PhReflection.hpp"
#include "PhScriptHook.hpp"

PhComponent2d::PhComponent2d() = default;
PhComponent2d::~PhComponent2d() = default;

PhNode2d *PhComponent2d::getNode() const {
  return static_cast<PhNode2d *>(ownerNode());
}

void PhComponent2d::onOwnerChanged() { notifyPropertyChanged("node"); }

void PhComponent2d::onContactBegin(PhNode2d *other) {
  phCallScriptHook(this, "onContactBegin", other);
}
void PhComponent2d::onContactEnd(PhNode2d *other) {
  phCallScriptHook(this, "onContactEnd", other);
}
void PhComponent2d::onSensorEnter(PhNode2d *other) {
  phCallScriptHook(this, "onSensorEnter", other);
}
void PhComponent2d::onSensorExit(PhNode2d *other) {
  phCallScriptHook(this, "onSensorExit", other);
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
      .base_class<PhNodeComponent>()
      .readonly_property("node", &PhComponent2d::getNode)
      .method("getNode", &PhComponent2d::getNode)
      .virtual_method("onContactBegin", &PhComponent2d::onContactBegin)
      .params({"other"})
      .virtual_method("onContactEnd", &PhComponent2d::onContactEnd)
      .params({"other"})
      .virtual_method("onSensorEnter", &PhComponent2d::onSensorEnter)
      .params({"other"})
      .virtual_method("onSensorExit", &PhComponent2d::onSensorExit)
      .params({"other"});
}
