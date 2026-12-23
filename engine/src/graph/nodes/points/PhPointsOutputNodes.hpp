#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhPointCloudResource;

// Points into a point cloud asset, without leaving the GPU: from there a Point
// Cloud component draws them, particles are born on them and copies of a mesh
// stand on them. What the asset held before is gone until it is loaded again.
//
// The CPU does not know where such points are: they cannot be clicked on one
// by one, nor saved to a file.
class PH_API PhPointsToResourceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointsToResourceNode();
  ~PhPointsToResourceNode() override;

  PhRef<PhPointCloudResource> pointCloud() const;
  void setPointCloud(PhRef<PhPointCloudResource> pointCloud);

  PhDiagnostic status() const;

  void process() override;
};

// How many points are shown, where they are on average and what box they take
// up, for the rest of a graph to go by. Worked out on the GPU and never waited
// for: the answer is some frames old, and of points that change every frame
// not all are asked about.
class PH_API PhAnalyzePointsNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAnalyzePointsNode();
  ~PhAnalyzePointsNode() override;

  void process() override;
  bool needsGraphTick() const override;
};
