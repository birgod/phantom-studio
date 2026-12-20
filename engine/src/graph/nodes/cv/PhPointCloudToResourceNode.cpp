#include "graph/nodes/cv/PhPointCloudToResourceNode.hpp"

#include "core/PhObjectMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhPointCloudResource.hpp"

struct PhPointCloudToResourceNode::Impl {
  PhRef<PhPointCloudResource> pointCloud;
  PhPointCloud *lastPushed = nullptr; // identity only; not dereferenced
};

PhPointCloudToResourceNode::PhPointCloudToResourceNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Point Cloud To Resource");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("pointCloud", "pointCloud");
}

PhPointCloudToResourceNode::~PhPointCloudToResourceNode() = default;

PhRef<PhPointCloudResource> PhPointCloudToResourceNode::pointCloud() const {
  return _impl->pointCloud;
}

void PhPointCloudToResourceNode::setPointCloud(
    PhRef<PhPointCloudResource> pointCloud) {
  _impl->pointCloud = std::move(pointCloud);
  _impl->lastPushed = nullptr;
  notifyPropertyChanged("pointCloud");
}

void PhPointCloudToResourceNode::process() {
  PhPointCloudResource *target = _impl->pointCloud.get();
  if (!target)
    return;

  auto ins = inputs();
  std::shared_ptr<PhPointCloud> cloud =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhPointCloud>();
  if (!cloud || cloud.get() == _impl->lastPushed)
    return;

  _impl->lastPushed = cloud.get();
  target->setDynamic(true);
  // A copy: the resource owns what it draws, and the pin's cloud may be held
  // by other nodes too.
  target->setPointCloud(*cloud);
}

PH_REGISTRATION {
  PhType<PhPointCloudToResourceNode>("PointCloudToResourceNode")
      .module("Graph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property("pointCloud", &PhPointCloudToResourceNode::pointCloud,
                &PhPointCloudToResourceNode::setPointCloud)
      .meta(PhMeta::NoLease);
}
