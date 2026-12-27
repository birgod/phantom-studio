#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhTimelineHost.hpp"
#include "scene/composite/PhLayerComponent.hpp"

// A timeline played in a Composite scene (PhTimelineHost).
class PH_API PhTimelineLayerComponent
    : public PhTimelineHostOf<PhLayerComponent> {
public:
  PhTimelineLayerComponent();
  ~PhTimelineLayerComponent() override;
};
