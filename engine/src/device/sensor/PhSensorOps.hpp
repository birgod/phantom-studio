#pragma once

#include "PhApi.hpp"
#include "PhPointCloud.hpp"
#include "PhSensor.hpp"
#include <memory>

class PhImage;

// Conversions from sensor samples to what the rest of the engine consumes --
// point clouds and viewable images. Dependency free, so they are the common
// ground every consumer meets on: graph nodes, the 3D view, sensor video for
// 2D scenes, and adapters in plugins (OpenCV, PCL) that start from the same
// samples.
namespace PhSensorOps {

struct PointCloudParams {
  // Take every stride-th pixel in each direction: 2 is a quarter of the
  // points, which is usually what a live view wants.
  int stride = 1;
  // Readings outside [minDepth, maxDepth] metres are dropped. A zero bound
  // falls back to the sample's own working range.
  float minDepth = 0.0f;
  float maxDepth = 0.0f;
  PhSensorAxes axes = PhSensorAxes::Scene;
};

// Depth image (R32F metres) -> points. With `color` (RGB8 / RGBA8 / R8 / BGR
// of the same size as the depth: registered), each point takes its pixel's
// colour; otherwise points are white. Intensity carries the depth.
PH_API PhPointCloud depthToPointCloud(const PhImage &depth,
                                      const PhSensorIntrinsics &intrinsics,
                                      const PhImage *color,
                                      const PointCloudParams &params = {});

// The sample form: coloured by the sample's registered colour when it has one,
// cut to its working range unless `params` says otherwise, stamped with its
// time.
PH_API PhPointCloud depthToPointCloud(const PhDepthFrame &frame,
                                      const PointCloudParams &params = {});

// A planar scan -> points. They lie in the scanner's plane (z = 0 of its frame:
// x forward, y left), which in scene axes is the floor (x, z). Intensity
// carries the device's intensity, or the range when it reports none.
PH_API PhPointCloud scanToPointCloud(const PhLaserScanFrame &frame,
                                     PhSensorAxes axes = PhSensorAxes::Scene);

// A 3D scanner's cloud -> points in the chosen axes: its own frame (x forward,
// y left, z up) passed through, or turned into scene axes. Colour and
// intensity kept; a point without intensity takes its distance. Returns
// outside the sample's working range are dropped.
PH_API PhPointCloud cloudToPointCloud(const PhPointCloudFrame &frame,
                                      PhSensorAxes axes = PhSensorAxes::Scene);

// Depth (R32F metres) -> RGBA8 for looking at: near is warm, far is cool,
// no reading is transparent black. Zero bounds use the image's own min / max.
PH_API std::shared_ptr<PhImage> colorizeDepth(const PhImage &depth,
                                              float minDepth = 0.0f,
                                              float maxDepth = 0.0f);

} // namespace PhSensorOps
