#include "scene/composite/components/PhGraphLayerComponent.hpp"

PhGraphLayerComponent::PhGraphLayerComponent() { setName("Graph"); }
PhGraphLayerComponent::~PhGraphLayerComponent() = default;

PH_REGISTRATION {
  PhType<PhGraphLayerComponent> type("GraphLayerComponent");
  type.module("SceneComposite").constructor<>().base_class<PhLayerComponent>();
  phRegisterGraphHost(type);
}
