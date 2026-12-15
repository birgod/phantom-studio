#pragma once

#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/graph/PhGraphHost.hpp"

// A node graph of the project on a layer of a Composite scene (PhGraphPlayer).
class PH_API PhGraphLayerComponent : public PhGraphHost<PhLayerComponent> {
public:
  PhGraphLayerComponent();
  ~PhGraphLayerComponent() override;
};
