#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

class PhPointCloudResource;

// Bridges a graph point cloud onto a point cloud resource, the way Image To
// Texture bridges an image onto a texture: point a Point Cloud renderer at the
// same resource to see a sensor live in the scene. Marks the resource dynamic,
// since it will be rewritten every frame.
class PH_API PhPointCloudToResourceNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPointCloudToResourceNode();
  ~PhPointCloudToResourceNode() override;

  PhRef<PhPointCloudResource> pointCloud() const;
  void setPointCloud(PhRef<PhPointCloudResource> pointCloud);

  void process() override;
};
