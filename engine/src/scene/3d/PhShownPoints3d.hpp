#pragma once

#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhNode3d;
class PhPointCloudResource;

// The points a node shows, for what works on another node's: those of its
// point cloud renderer, else what its sensor measures.
struct PhShownPoints3d {
  std::shared_ptr<PhPointCloudResource> cloud; // null when it shows none
  PhMatrix4f toWorld = PhMatrix4f::Identity();

  PH_API static PhShownPoints3d of(const PhNode3d &node);
};
