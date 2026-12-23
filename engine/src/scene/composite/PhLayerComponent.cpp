#include "scene/composite/PhLayerComponent.hpp"

#include "core/PhObjectScript.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <memory>

PhLayerComponent::PhLayerComponent() = default;
PhLayerComponent::~PhLayerComponent() = default;

PhLayer *PhLayerComponent::layer() const {
  return static_cast<PhLayer *>(ownerNode());
}

void PhLayerComponent::onPointerDown(const PhLayerPointer &pointer) {
  phCallScriptHook(this, "onPointerDown",
                   std::make_shared<PhLayerPointer>(pointer));
}
void PhLayerComponent::onPointerUp(const PhLayerPointer &pointer) {
  phCallScriptHook(this, "onPointerUp",
                   std::make_shared<PhLayerPointer>(pointer));
}
void PhLayerComponent::onPointerMove(const PhLayerPointer &pointer) {
  phCallScriptHook(this, "onPointerMove",
                   std::make_shared<PhLayerPointer>(pointer));
}
void PhLayerComponent::onPointerScroll(const PhLayerPointer &pointer) {
  phCallScriptHook(this, "onPointerScroll",
                   std::make_shared<PhLayerPointer>(pointer));
}

PH_REGISTRATION {
  PhType<PhLayerPointer>("LayerPointer")
      .module("SceneComposite")
      .constructor<>()
      .property("position", &PhLayerPointer::at)
      .meta(PhMeta::Description,
            "In the layer's pixels from its top-left, y down")
      .property("size", &PhLayerPointer::size)
      .meta(PhMeta::Description, "Of the layer, in pixels")
      .property("button", &PhLayerPointer::button)
      .meta(PhMeta::Description, "0 left, 1 middle, 2 right")
      .property("pointer", &PhLayerPointer::pointer)
      .meta(PhMeta::Description,
            "Which device: a press and its release share one")
      .property("scroll", &PhLayerPointer::scroll)
      .meta(PhMeta::Description,
            "How far a wheel turned, in notches (+y away from the user)");

  PhType<PhLayerComponent>("LayerComponent")
      .module("SceneComposite")
      // See PhComponent3d: a scripted component is one of these with a script
      // in its slot.
      .constructor<>()
      // How it reads in Add Component: what you are adding is a script.
      .typeMeta(PhMeta::NodePreset, "Script")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .scriptable()
      .base<PhComponent>()
      .readOnlyProperty("layer", &PhLayerComponent::layer)
      .virtualMethod("onPointerDown", &PhLayerComponent::onPointerDown)
      .params({"event"})
      .virtualMethod("onPointerUp", &PhLayerComponent::onPointerUp)
      .params({"event"})
      .virtualMethod("onPointerMove", &PhLayerComponent::onPointerMove)
      .params({"event"})
      .virtualMethod("onPointerScroll", &PhLayerComponent::onPointerScroll)
      .params({"event"});
}
