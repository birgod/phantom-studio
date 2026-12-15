#pragma once

#include "reflection/PhApi.hpp"
#include "scene/2d/PhComponent2d.hpp"
#include "scene/graph/PhGraphHost.hpp"

// A node graph of the project on a node of a 2D scene (PhGraphPlayer).
class PH_API PhGraphComponent2d : public PhGraphHost<PhComponent2d> {
public:
  PhGraphComponent2d();
  ~PhGraphComponent2d() override;
};
