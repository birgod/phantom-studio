#include "scene/2d/PhComponent2d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scripting/PhScriptHook.hpp"

#include <memory>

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

void PhComponent2d::onPointerDown(const PhPointerEvent2d &event) {
  phCallScriptHook(this, "onPointerDown",
                   std::make_shared<PhPointerEvent2d>(event));
}
void PhComponent2d::onPointerUp(const PhPointerEvent2d &event) {
  phCallScriptHook(this, "onPointerUp",
                   std::make_shared<PhPointerEvent2d>(event));
}
void PhComponent2d::onPointerEnter(const PhPointerEvent2d &event) {
  phCallScriptHook(this, "onPointerEnter",
                   std::make_shared<PhPointerEvent2d>(event));
}
void PhComponent2d::onPointerExit(const PhPointerEvent2d &event) {
  phCallScriptHook(this, "onPointerExit",
                   std::make_shared<PhPointerEvent2d>(event));
}
void PhComponent2d::onPointerMove(const PhPointerEvent2d &event) {
  phCallScriptHook(this, "onPointerMove",
                   std::make_shared<PhPointerEvent2d>(event));
}
void PhComponent2d::onPointerScroll(const PhPointerEvent2d &event) {
  phCallScriptHook(this, "onPointerScroll",
                   std::make_shared<PhPointerEvent2d>(event));
}

PH_REGISTRATION {
  PhType<PhPointerEvent2d>("PointerEvent2d")
      .module("Scene2d")
      .constructor<>()
      .property("position", &PhPointerEvent2d::position)
      .meta(PhMeta::Description, "Where in the world")
      .property("button", &PhPointerEvent2d::button)
      .meta(PhMeta::Description, "0 left, 1 middle, 2 right")
      .property("pointer", &PhPointerEvent2d::pointer)
      .meta(PhMeta::Description,
            "Which device: a press and its release share one")
      .property("scroll", &PhPointerEvent2d::scroll)
      .meta(PhMeta::Description,
            "How far a wheel turned, in notches (+y away from the user)");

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
      .params({"other"})
      .virtual_method("onPointerDown", &PhComponent2d::onPointerDown)
      .params({"event"})
      .virtual_method("onPointerUp", &PhComponent2d::onPointerUp)
      .params({"event"})
      .virtual_method("onPointerEnter", &PhComponent2d::onPointerEnter)
      .params({"event"})
      .virtual_method("onPointerExit", &PhComponent2d::onPointerExit)
      .params({"event"})
      .virtual_method("onPointerMove", &PhComponent2d::onPointerMove)
      .params({"event"})
      .virtual_method("onPointerScroll", &PhComponent2d::onPointerScroll)
      .params({"event"});
}
