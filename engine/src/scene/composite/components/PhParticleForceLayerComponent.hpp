#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhParticleForceHost.hpp"
#include "scene/composite/PhLayerComponent.hpp"

// A force on the particles of the canvas it is on (PhParticleForceHost). The
// layer's own rect is its area, or what fits into that of a circle. A wind
// blows up the layer, a vortex goes round its middle, against the clock. A
// metre is as many pixels as each emitter's own.
class PH_API PhParticleForceLayerComponent
    : public PhParticleForceHost<PhLayerComponent> {
public:
  PhParticleForceLayerComponent();
  ~PhParticleForceLayerComponent() override;

  PhVector2f preferredLayerSize() const override;
};
