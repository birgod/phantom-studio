#pragma once

#include "PhApi.hpp"
#include "PhGraphNode.hpp"
#include "PhSensor.hpp"
#include <memory>

// Frames -> point cloud: the depth image deprojected through its intrinsics
// (coloured when a colour image shares its grid), or a planar scan laid out by
// its angles. The cloud is stamped with the frames' time and device, and
// records which axes it is in -- see PhSensorAxes.
//
// "pointCloud" carries a PhPointCloud for downstream nodes (a PCL filter, a
// resource for the renderer, a planner); "count" is how many points survived
// the range cut.
class PH_API PhSensorPointCloudNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSensorPointCloudNode();
  ~PhSensorPointCloudNode() override;

  int stride() const;
  void setStride(int stride);
  // 0 = the frame's own working range.
  float minDepth() const;
  void setMinDepth(float metres);
  float maxDepth() const;
  void setMaxDepth(float metres);
  PhSensorAxes axes() const;
  void setAxes(PhSensorAxes axes);

  void process() override;
};
