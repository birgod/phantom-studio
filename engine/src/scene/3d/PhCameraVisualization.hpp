#pragma once

#include "PhApi.hpp"
#include "PhVector.hpp"
#include <array>

class PhCameraComponent3d;

struct PH_API PhCameraVisualization {
  PhVector3f origin;
  std::array<PhVector3f, 4> corners;
  std::array<PhVector3f, 3> marker;
};

PH_API bool phBuildCameraVisualization(const PhCameraComponent3d &camera,
                                       PhCameraVisualization &visualization);
