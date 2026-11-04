#pragma once

#include "PhApi.hpp"
#include "PhImage.hpp"
#include "PhPointCloud.hpp"
#include "PhSensors.hpp"
#include <memory>

// A depth camera's measurement: an image of distances. What sets it apart from
// a laser measuring range (PhRange.hpp) is the pixel grid and the lens, which
// are what register it to a colour image and turn it back into points. The
// sample is the same whoever produced it: a RealSense, a ROS topic, a
// simulator.

struct PhDepthFrame {
  static constexpr const char *kKind = "Depth";
  PhSensorStamp stamp;
  // R32F, metres along the optical axis; 0 = no reading.
  std::shared_ptr<const PhImage> depth;
  PhSensorIntrinsics intrinsics;
  // The working range; a reading outside it is noise. 0 = unknown.
  float minRange = 0.0f;
  float maxRange = 0.0f;
  // Colour on the same pixel grid, when the device registers one to the
  // other: color(x, y) is the colour of the point depth(x, y) measured. What
  // colours a point cloud. Null when there is none.
  std::shared_ptr<const PhImage> color;
};

using PhDepthSensor = PhSensorOf<PhDepthFrame>;

// Depth as colour, warm near and cool far.
PH_API std::shared_ptr<const PhImage>
phSensorPicture(const PhDepthFrame &frame, const PhSensorViewParams &params);
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhDepthFrame &frame, const PhSensorViewParams &params);
inline PhSensorIntrinsics phSensorIntrinsics(const PhDepthFrame &frame) {
  return frame.intrinsics;
}

namespace PhDepthOps {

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

// Depth (R32F metres) -> RGBA8 for looking at: near is warm, far is cool,
// no reading is transparent black. Zero bounds use the image's own min / max.
PH_API std::shared_ptr<PhImage> colorizeDepth(const PhImage &depth,
                                              float minDepth = 0.0f,
                                              float maxDepth = 0.0f);

} // namespace PhDepthOps
