#pragma once

#include "PhPclAsyncNode.hpp"
#include "PhPclSegmentation.hpp"

// A cloud split into smooth surfaces (PCL's region growing): neighbours whose
// normals turn by less than Smoothness join. `pointCloud` out is the cloud in a
// colour for each part; `clusters` one row each (points, centre x y z, min x y
// z, max x y z).
class PhPclRegionGrowingNode : public PhPclAsyncNode {
public:
  PhPclRegionGrowingNode();
  ~PhPclRegionGrowingNode() override;

  PhPcl::RegionGrowingSettings settings;
  bool keepRest = true;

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
