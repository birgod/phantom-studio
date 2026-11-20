#pragma once

#include "core/PhVoxelGrid.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Point cloud -> one point per voxel (PhVoxelGrid): thinned to an even
// spacing, each point the mean (or the centre) of a voxel and coloured by the
// mean of its points; intensity is how many points it holds. The centres drawn
// as cubes the voxel's size (PhPointShape::Cube) are the voxels themselves.
class PH_API PhVoxelizeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVoxelizeNode();
  ~PhVoxelizeNode() override;

  float voxelSize() const;
  void setVoxelSize(float metres);
  int minPoints() const;
  void setMinPoints(int points);
  PhVoxelPoint point() const;
  void setPoint(PhVoxelPoint point);

  void process() override;
};
