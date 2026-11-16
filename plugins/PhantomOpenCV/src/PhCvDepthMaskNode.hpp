#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>

// Depth image (R32F metres) -> R8 mask, 255 where the reading lies within
// [minDepth, maxDepth]: what is on the table and not the floor or the wall
// behind it. Pixels with no reading are never in. `cleanup` opens the mask
// with a small kernel, which removes the speckle depth sensors leave at edges.
class PhCvDepthMaskNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvDepthMaskNode();
  ~PhCvDepthMaskNode() override;

  float minDepth() const;
  void setMinDepth(float metres);
  float maxDepth() const;
  void setMaxDepth(float metres);
  bool cleanup() const;
  void setCleanup(bool cleanup);

  void process() override;
};
