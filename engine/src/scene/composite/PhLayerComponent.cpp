#include "scene/composite/PhLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/composite/PhLayer.hpp"

PhLayerComponent::PhLayerComponent() = default;
PhLayerComponent::~PhLayerComponent() = default;

PhLayer *PhLayerComponent::getLayer() const {
  return static_cast<PhLayer *>(ownerNode());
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
      .base_class<PhNodeComponent>()
      .readonly_property("layer", &PhLayerComponent::getLayer)
      .method("getLayer", &PhLayerComponent::getLayer);
}
