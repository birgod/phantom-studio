#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/PhTimelineHost.hpp"

// A timeline played in a 3D scene (PhTimelineHost).
class PH_API PhTimelineComponent3d : public PhTimelineHostOf<PhComponent3d> {
public:
  PhTimelineComponent3d();
  ~PhTimelineComponent3d() override;
};
