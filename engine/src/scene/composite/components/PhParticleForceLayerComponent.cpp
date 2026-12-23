#include "scene/composite/components/PhParticleForceLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"

PhParticleForceLayerComponent::PhParticleForceLayerComponent() {
  setName("Particle Force");
}
PhParticleForceLayerComponent::~PhParticleForceLayerComponent() = default;

PhVector2f PhParticleForceLayerComponent::preferredLayerSize() const {
  return {400.0f, 400.0f};
}

PH_REGISTRATION {
  PhType<PhParticleForceLayerComponent> type("ParticleForceLayerComponent");
  type.module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::PresetCategory, "Composite");
  phRegisterParticleForce(type);
}
