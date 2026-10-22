#pragma once

#include "PhApi.hpp"
#include "PhPointCloud.hpp"
#include "PhSensor.hpp"
#include <memory>

class PhImage;
class PhTensor;

// Conversions from sensor frames to what the rest of the engine consumes --
// point clouds, viewable images, tensors. Dependency free, so they are the
// common ground every adapter meets on: an OpenCV or PCL plugin converts from
// these results (or from the frames directly, whose layouts are documented in
// PhSensor.hpp) and a simulator only has to produce frames to get all of this.
namespace PhSensorOps {

struct PointCloudParams {
  // Take every stride-th pixel in each direction: 2 is a quarter of the
  // points, which is usually what a live view wants.
  int stride = 1;
  // Readings outside [minDepth, maxDepth] metres are dropped. A zero bound
  // falls back to the frame's own working range.
  float minDepth = 0.0f;
  float maxDepth = 0.0f;
  PhSensorAxes axes = PhSensorAxes::Scene;
};

// Depth image (R32F metres) -> points. With `color` (RGB8 / RGBA8 / R8 of the
// same size as the depth: aligned), each point takes its pixel's colour;
// otherwise points are white. Intensity carries the depth.
PH_API PhPointCloud depthToPointCloud(const PhImage &depth,
                                      const PhSensorIntrinsics &intrinsics,
                                      const PhImage *color,
                                      const PointCloudParams &params = {});

// The frame-set form: the depth frame, coloured by the colour frame when the
// two share a pixel grid (aligned, or the same camera), stamped with the
// set's time and device. Scans (PhSensorStreamKind::Scan) are converted too,
// so one node serves both. Empty when the set holds neither.
PH_API PhPointCloud framesToPointCloud(const PhSensorFrameSet &frames,
                                       const PointCloudParams &params = {});

// Planar scan -> points in the scanner's plane (z = 0 of its frame: x forward,
// y left). In scene axes the plane is the floor (x, -z). Intensity carries the
// range.
PH_API PhPointCloud scanToPointCloud(const PhSensorFrame &scan,
                                     PhSensorAxes axes = PhSensorAxes::Scene);

// Depth (R32F metres) -> RGBA8 for looking at: near is warm, far is cool,
// no reading is transparent black. Zero bounds use the image's own min / max.
PH_API std::shared_ptr<PhImage> colorizeDepth(const PhImage &depth,
                                              float minDepth = 0.0f,
                                              float maxDepth = 0.0f);

// A reading frame's values as a 1-D float tensor ([N]): what an ML node or a
// policy takes. Null for an image frame.
PH_API std::shared_ptr<PhTensor> valuesToTensor(const PhSensorFrame &frame);

} // namespace PhSensorOps
