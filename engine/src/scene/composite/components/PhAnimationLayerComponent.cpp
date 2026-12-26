#include "scene/composite/components/PhAnimationLayerComponent.hpp"

PhAnimationLayerComponent::PhAnimationLayerComponent() { setName("Animation"); }
PhAnimationLayerComponent::~PhAnimationLayerComponent() = default;

PH_REGISTRATION {
  PhType<PhAnimationLayerComponent> type("AnimationLayerComponent");
  type.module("SceneComposite").constructor<>().base<PhLayerComponent>();
  phRegisterAnimationHost(type);
}
