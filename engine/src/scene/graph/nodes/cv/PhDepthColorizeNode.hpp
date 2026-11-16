#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Depth image (R32F metres) -> RGBA8 for looking at: near is warm, far is cool,
// pixels with no reading are transparent. Zero bounds follow the image's own
// nearest and farthest reading, which flickers as things move; set both for a
// steady scale.
class PH_API PhDepthColorizeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhDepthColorizeNode();
  ~PhDepthColorizeNode() override;

  float minDepth() const;
  void setMinDepth(float metres);
  float maxDepth() const;
  void setMaxDepth(float metres);

  void process() override;
};
