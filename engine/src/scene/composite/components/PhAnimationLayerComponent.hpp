#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhAnimationHost.hpp"
#include "scene/composite/PhLayerComponent.hpp"

// Animation clips played on a node of a Composite scene (PhAnimationHost).
class PH_API PhAnimationLayerComponent
    : public PhAnimationHostOf<PhLayerComponent> {
public:
  PhAnimationLayerComponent();
  ~PhAnimationLayerComponent() override;
};
