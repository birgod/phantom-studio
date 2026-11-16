#include "scene/graph/nodes/cv/PhDepthToPointCloudNode.hpp"

#include "device/depthcamera/PhDepthCamera.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

#include <algorithm>

struct PhDepthToPointCloudNode::Impl {
  PhDepthOps::PointCloudParams params{.stride = 2};
  // The sample the current cloud was made from: a graph that steps faster
  // than the sensor sees the same sample again, and deprojecting it twice is
  // waste. Held, so its address cannot be reused by a later sample.
  std::shared_ptr<PhDepthFrame> lastFrame;
  std::shared_ptr<PhPointCloud> cloud;
};

PhDepthToPointCloudNode::PhDepthToPointCloudNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Depth To Point Cloud");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("frame", "depthFrame");
  addOutput("pointCloud", "pointCloud");
  addOutput("count", "number");
}

PhDepthToPointCloudNode::~PhDepthToPointCloudNode() = default;

int PhDepthToPointCloudNode::stride() const { return _impl->params.stride; }

void PhDepthToPointCloudNode::setStride(int stride) {
  stride = std::max(1, stride);
  if (_impl->params.stride == stride)
    return;
  _impl->params.stride = stride;
  _impl->lastFrame.reset();
  notifyPropertyChanged("stride");
}

float PhDepthToPointCloudNode::minDepth() const {
  return _impl->params.minDepth;
}

void PhDepthToPointCloudNode::setMinDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->params.minDepth == metres)
    return;
  _impl->params.minDepth = metres;
  _impl->lastFrame.reset();
  notifyPropertyChanged("minDepth");
}

float PhDepthToPointCloudNode::maxDepth() const {
  return _impl->params.maxDepth;
}

void PhDepthToPointCloudNode::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->params.maxDepth == metres)
    return;
  _impl->params.maxDepth = metres;
  _impl->lastFrame.reset();
  notifyPropertyChanged("maxDepth");
}

PhSensorAxes PhDepthToPointCloudNode::axes() const {
  return _impl->params.axes;
}

void PhDepthToPointCloudNode::setAxes(PhSensorAxes axes) {
  if (_impl->params.axes == axes)
    return;
  _impl->params.axes = axes;
  _impl->lastFrame.reset();
  notifyPropertyChanged("axes");
}

void PhDepthToPointCloudNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhDepthFrame> frame =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhDepthFrame>();

  if (!frame) {
    _impl->cloud.reset();
    _impl->lastFrame.reset();
  } else if (frame != _impl->lastFrame) {
    _impl->cloud = std::make_shared<PhPointCloud>(
        PhDepthOps::depthToPointCloud(*frame, _impl->params));
    _impl->lastFrame = frame;
  }

  if (!outs.empty())
    outs[0]->setValue(_impl->cloud ? PhVariant(_impl->cloud) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(
        static_cast<double>(_impl->cloud ? _impl->cloud->getPointCount() : 0));
}

PH_REGISTRATION {
  PhType<PhDepthToPointCloudNode>("DepthToPointCloudNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property(
          "stride", [](const PhDepthToPointCloudNode &n) { return n.stride(); },
          [](PhDepthToPointCloudNode &n, int v) { n.setStride(v); })
      .property(
          "minDepth",
          [](const PhDepthToPointCloudNode &n) { return n.minDepth(); },
          [](PhDepthToPointCloudNode &n, float v) { n.setMinDepth(v); })
      .property(
          "maxDepth",
          [](const PhDepthToPointCloudNode &n) { return n.maxDepth(); },
          [](PhDepthToPointCloudNode &n, float v) { n.setMaxDepth(v); })
      .property(
          "axes",
          [](const PhDepthToPointCloudNode &n) {
            return static_cast<int>(n.axes());
          },
          [](PhDepthToPointCloudNode &n, int v) {
            n.setAxes(static_cast<PhSensorAxes>(v));
          })
      .meta(PhMeta::Enum, "SensorAxes");
}
