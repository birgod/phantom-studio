#include "PhSensorStreamNode.hpp"
#include "PhGraphPort.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhSensorOps.hpp"
#include "PhTensor.hpp"
#include <algorithm>

struct PhSensorStreamNode::Impl {
  PhSensorStreamKind kind = PhSensorStreamKind::Depth;
  int index = 0;
};

PhSensorStreamNode::PhSensorStreamNode() : _impl(std::make_unique<Impl>()) {
  setName("Sensor Stream");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("frames", "sensorFrames");
  addOutput("image", "image");
  addOutput("values", "tensor");
  addOutput("value", "number");
  addOutput("vector", "vec3");
  addOutput("timestamp", "number");
  addOutput("present", "bool");
}

PhSensorStreamNode::~PhSensorStreamNode() = default;

PhSensorStreamKind PhSensorStreamNode::kind() const { return _impl->kind; }

void PhSensorStreamNode::setKind(PhSensorStreamKind kind) {
  if (_impl->kind == kind)
    return;
  _impl->kind = kind;
  notifyPropertyChanged("kind");
}

int PhSensorStreamNode::index() const { return _impl->index; }

void PhSensorStreamNode::setIndex(int index) {
  index = std::max(0, index);
  if (_impl->index == index)
    return;
  _impl->index = index;
  notifyPropertyChanged("index");
}

void PhSensorStreamNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhSensorFrameSet> frames =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhSensorFrameSet>();
  const PhSensorFrame *frame =
      frames ? frames->find(_impl->kind, _impl->index) : nullptr;

  PhVariant image;
  PhVariant values;
  double value = 0.0;
  PhVector3f vector = PhVector3f::Zero();
  double timestamp = 0.0;
  if (frame) {
    if (frame->image)
      image = PhVariant(std::const_pointer_cast<PhImage>(frame->image));
    if (auto tensor = PhSensorOps::valuesToTensor(*frame))
      values = PhVariant(tensor);
    if (!frame->values.empty())
      value = frame->values[0];
    for (size_t i = 0; i < std::min<size_t>(3, frame->values.size()); ++i)
      vector(static_cast<int>(i)) = frame->values[i];
    timestamp = static_cast<double>(frame->hostTimeNs) * 1e-9;
  }

  if (!outs.empty())
    outs[0]->setValue(image);
  if (outs.size() > 1)
    outs[1]->setValue(values);
  if (outs.size() > 2)
    outs[2]->setValue(value);
  if (outs.size() > 3)
    outs[3]->setValue(PhVariant(std::make_shared<PhVector3f>(vector)));
  if (outs.size() > 4)
    outs[4]->setValue(timestamp);
  if (outs.size() > 5)
    outs[5]->setValue(PhVariant(frame != nullptr));
}

PH_REGISTRATION {
  PhType<PhSensorStreamNode>("SensorStreamNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "Sensor")
      .property(
          "kind",
          [](const PhSensorStreamNode &n) { return static_cast<int>(n.kind()); },
          [](PhSensorStreamNode &n, int v) {
            n.setKind(static_cast<PhSensorStreamKind>(v));
          })
      .meta(PhMeta::Enum, "SensorStreamKind")
      .property(
          "index", [](const PhSensorStreamNode &n) { return n.index(); },
          [](PhSensorStreamNode &n, int v) { n.setIndex(v); });
}
