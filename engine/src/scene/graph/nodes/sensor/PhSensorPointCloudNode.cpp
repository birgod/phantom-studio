#include "PhSensorPointCloudNode.hpp"
#include "PhGraphPort.hpp"
#include "PhReflection.hpp"
#include "PhSensorOps.hpp"
#include <algorithm>

struct PhSensorPointCloudNode::Impl {
  PhSensorOps::PointCloudParams params{.stride = 2};
  // The set the current cloud was made from: a graph that steps faster than
  // the sensor sees the same set again, and deprojecting it twice is waste.
  const PhSensorFrameSet *lastFrames = nullptr; // identity only
  uint64_t lastSequence = 0;
  std::shared_ptr<PhPointCloud> cloud;
};

PhSensorPointCloudNode::PhSensorPointCloudNode()
    : _impl(std::make_unique<Impl>()) {
  setName("Sensor Point Cloud");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("frames", "sensorFrames");
  addOutput("pointCloud", "pointCloud");
  addOutput("count", "number");
}

PhSensorPointCloudNode::~PhSensorPointCloudNode() = default;

int PhSensorPointCloudNode::stride() const { return _impl->params.stride; }

void PhSensorPointCloudNode::setStride(int stride) {
  stride = std::max(1, stride);
  if (_impl->params.stride == stride)
    return;
  _impl->params.stride = stride;
  _impl->lastFrames = nullptr;
  notifyPropertyChanged("stride");
}

float PhSensorPointCloudNode::minDepth() const {
  return _impl->params.minDepth;
}

void PhSensorPointCloudNode::setMinDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->params.minDepth == metres)
    return;
  _impl->params.minDepth = metres;
  _impl->lastFrames = nullptr;
  notifyPropertyChanged("minDepth");
}

float PhSensorPointCloudNode::maxDepth() const {
  return _impl->params.maxDepth;
}

void PhSensorPointCloudNode::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->params.maxDepth == metres)
    return;
  _impl->params.maxDepth = metres;
  _impl->lastFrames = nullptr;
  notifyPropertyChanged("maxDepth");
}

PhSensorAxes PhSensorPointCloudNode::axes() const {
  return _impl->params.axes;
}

void PhSensorPointCloudNode::setAxes(PhSensorAxes axes) {
  if (_impl->params.axes == axes)
    return;
  _impl->params.axes = axes;
  _impl->lastFrames = nullptr;
  notifyPropertyChanged("axes");
}

void PhSensorPointCloudNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhSensorFrameSet> frames =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhSensorFrameSet>();

  if (!frames) {
    _impl->cloud.reset();
    _impl->lastFrames = nullptr;
  } else if (frames.get() != _impl->lastFrames ||
             frames->sequence != _impl->lastSequence) {
    _impl->cloud = std::make_shared<PhPointCloud>(
        PhSensorOps::framesToPointCloud(*frames, _impl->params));
    _impl->lastFrames = frames.get();
    _impl->lastSequence = frames->sequence;
  }

  if (!outs.empty())
    outs[0]->setValue(_impl->cloud ? PhVariant(_impl->cloud) : PhVariant());
  if (outs.size() > 1)
    outs[1]->setValue(
        static_cast<double>(_impl->cloud ? _impl->cloud->getPointCount() : 0));
}

PH_REGISTRATION {
  PhType<PhSensorPointCloudNode>("SensorPointCloudNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Sensor")
      .property(
          "stride", [](const PhSensorPointCloudNode &n) { return n.stride(); },
          [](PhSensorPointCloudNode &n, int v) { n.setStride(v); })
      .property(
          "minDepth",
          [](const PhSensorPointCloudNode &n) { return n.minDepth(); },
          [](PhSensorPointCloudNode &n, float v) { n.setMinDepth(v); })
      .property(
          "maxDepth",
          [](const PhSensorPointCloudNode &n) { return n.maxDepth(); },
          [](PhSensorPointCloudNode &n, float v) { n.setMaxDepth(v); })
      .property(
          "axes",
          [](const PhSensorPointCloudNode &n) {
            return static_cast<int>(n.axes());
          },
          [](PhSensorPointCloudNode &n, int v) {
            n.setAxes(static_cast<PhSensorAxes>(v));
          })
      .meta(PhMeta::Enum, "SensorAxes");
}
