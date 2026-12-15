#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/graph/PhGraphHost.hpp"

// A node graph of the project on a node of a 3D scene (PhGraphPlayer).
class PH_API PhGraphComponent3d : public PhGraphHost<PhComponent3d> {
public:
  PhGraphComponent3d();
  ~PhGraphComponent3d() override;
};
