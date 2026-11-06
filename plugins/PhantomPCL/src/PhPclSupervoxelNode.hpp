#pragma once

#include "PhPclAsyncNode.hpp"
#include "PhPclSegmentation.hpp"

// A cloud as supervoxels (PCL's VCCS): small patches alike in colour, place and
// normal. `pointCloud` out is the cloud in a colour for each patch,
// `centroids` one point each, `adjacency` the patches that touch as rows of
// two indices into `centroids`, `clusters` one row each (points, centre x y z,
// min x y z, max x y z).
class PhPclSupervoxelNode : public PhPclAsyncNode {
public:
  PhPclSupervoxelNode();
  ~PhPclSupervoxelNode() override;

  PhPcl::SupervoxelSettings settings;

protected:
  bool snapshot(const std::shared_ptr<const PhPointCloud> &cloud) override;
  void compute() override;
  void adopt() override;
  void publish() override;
  void clear() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
