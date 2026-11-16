#pragma once

#include "calibration/PhGrayCode.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhMesh3d;

// The shape of what a projector lights, from a scan alone: once a camera and a
// projector are known to each other, each camera pixel and the projector pixel
// it saw are two rays to one place on the surface. No board on the surface and
// no model of the room: the scan is the measurement.

// Where a camera ray and a projector ray meet, in the camera's optical frame
// (x right, y down, z forward). `projectorFromCamera` takes the camera's
// optical frame into the projector's. False when the rays run parallel or meet
// behind either. `error` is how far, in pixels, the place lands from what each
// of the two saw: the worse of the two.
PH_API bool phTriangulate(const PhCameraIntrinsics &camera,
                          const PhCameraIntrinsics &projector,
                          const PhMatrix4f &projectorFromCamera,
                          const PhVector2f &cameraPixel,
                          const PhVector2f &projectorPixel, PhVector3f &point,
                          float &error);

struct PhScanSurfaceOptions {
  // Pixels a place may land from what either saw and still count: more is a
  // pixel read wrong, or a camera and projector that do not agree.
  float tolerance = 2.0f;
  // How many times further apart than the camera's spacing two neighbouring
  // places may be and still be joined: further is the edge of one thing in
  // front of another, not a face. A face seen at a slant stretches too.
  float edgeLimit = 8.0f;
};

// Every node of a scan, triangulated: in the camera's optical frame.
struct PH_API PhScanSurface {
  int columns = 0;
  int rows = 0;
  int spacing = 0; // camera pixels between nodes
  int cameraWidth = 0;
  int cameraHeight = 0;
  std::vector<PhVector3f> points; // along the rows
  std::vector<uint8_t> known;
  size_t triangulated = 0;
  size_t refused = 0; // read by the scan, but beyond the tolerance
  double rms = 0.0;   // pixels, over those triangulated
  std::string error;

  bool isKnown(int column, int row) const {
    return known[static_cast<size_t>(row) * columns + column] != 0;
  }
  const PhVector3f &at(int column, int row) const {
    return points[static_cast<size_t>(row) * columns + column];
  }
};

// `camera` is for the scan's picture; `projector` for the area scanned.
PH_API PhScanSurface phReconstructScan(
    const PhProjectionSamples &samples, const PhCameraIntrinsics &camera,
    const PhCameraIntrinsics &projector, const PhMatrix4f &projectorFromCamera,
    const PhScanSurfaceOptions &options = {});

// Two cameras that watched one scan: for each node of the first, the pixel of
// the second that saw the same projector pixel. It has the form of a scan with
// the second camera standing for the projector (its "projector" is the second
// camera's picture), so everything that takes a scan takes it: the two cameras
// are related (phSolveTwoViews) and the room triangulated between them
// (phReconstructScan), and the projector needs no calibration at all. Invalid
// if the two did not watch the same pattern.
PH_API PhProjectionSamples phCrossScans(const PhProjectionSamples &first,
                                        const PhProjectionSamples &second);

// A surface's places joined into triangles where they are neighbours, in a
// scene's axes at the camera's eye (x right, y up, z forward): put it on a node
// where the camera is, and it lies where the camera saw it. Facing the camera.
// Its texture is the camera's picture (u, v from the top left), so the white
// frame of the scan lays the room's own look over it. Null if no triangle
// could be made.
PH_API std::shared_ptr<PhMesh3d>
phScanSurfaceMesh(const PhScanSurface &surface,
                  const PhScanSurfaceOptions &options = {});
