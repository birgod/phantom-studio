#include "scene/composite/components/PhTimelineLayerComponent.hpp"

PhTimelineLayerComponent::PhTimelineLayerComponent() = default;
PhTimelineLayerComponent::~PhTimelineLayerComponent() = default;

PH_REGISTRATION {
  PhType<PhTimelineLayerComponent> type("TimelineLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite");
  phRegisterTimelineHost(type);
}
