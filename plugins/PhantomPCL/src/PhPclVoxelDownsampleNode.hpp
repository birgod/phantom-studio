#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>

// Point cloud -> one point per occupied voxel of side `leafSize` metres, at the
// voxel's centroid and mean colour (PhPcl::voxelDownsample). Sits between a
// sensor and anything that pays per point: rendering, collision, a planner.
class PhPclVoxelDownsampleNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPclVoxelDownsampleNode();
  ~PhPclVoxelDownsampleNode() override;

  float leafSize() const;
  void setLeafSize(float metres);

  void process() override;
};
