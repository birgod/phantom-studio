#pragma once

#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/PhTimelineHost.hpp"

// A timeline played in a 2D scene (PhTimelineHost).
class PH_API PhTimelineComponent2d : public PhTimelineHostOf<PhComponent2d> {
public:
  PhTimelineComponent2d();
  ~PhTimelineComponent2d() override;
};
