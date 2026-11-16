#pragma once

#include "device/sensor/PhSensor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Depth sample -> point cloud: the depth image deprojected through its
// intrinsics, coloured by the registered colour image when the sample carries
// one, stamped with its time, and recording which axes it is in (see
// PhSensorAxes).
//
// "pointCloud" carries a PhPointCloud for downstream nodes (a PCL filter, a
// resource for the renderer, a planner); "count" is how many points survived
// the range cut.
class PH_API PhDepthToPointCloudNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDepthToPointCloudNode();
  ~PhDepthToPointCloudNode() override;

  int stride() const;
  void setStride(int stride);
  // 0 = the sample's own working range.
  float minDepth() const;
  void setMinDepth(float metres);
  float maxDepth() const;
  void setMaxDepth(float metres);
  PhSensorAxes axes() const;
  void setAxes(PhSensorAxes axes);

  void process() override;
};
