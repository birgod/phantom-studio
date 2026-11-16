#pragma once

#include "calibration/PhGrayCode.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string>
#include <vector>

class PhNode3d;
class PhScene3d;

// A place on a model that a scan says a projector pixel lights.
struct PhScanHit {
  PhVector3f world = PhVector3f::Zero();
  PhVector2f projector = PhVector2f::Zero(); // pixels of the area scanned
  PhVector2f uv = PhVector2f::Zero();        // of the model, from the top left
};

struct PhScanTrace {
  std::vector<PhScanHit> hits;
  size_t rays = 0;
  std::string error;
};

// What a scan says falls on what this scene models: each point the scan knows,
// as a ray from the camera that took it, into the scene. `camera` is the node
// of a Camera, or of a Panoramic Camera for a 360 degree one, placed where the
// real one was. About `most` rays, spread evenly. On the scene's own thread.
PH_API PhScanTrace phTraceScan(PhScene3d &scene, const PhNode3d &camera,
                               const PhProjectionSamples &samples, size_t most);
