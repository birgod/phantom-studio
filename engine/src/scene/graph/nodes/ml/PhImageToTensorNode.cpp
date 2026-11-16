#include "scene/graph/nodes/ml/PhImageToTensorNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhTensorOps.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhImageToTensorNode::Impl {
  int channels = 3;
  PhTensorLayout layout = PhTensorLayout::NCHW;
  float mean = 0.0f;
  float std = 1.0f;
};

PhImageToTensorNode::PhImageToTensorNode() : _impl(std::make_unique<Impl>()) {
  setName("Image To Tensor");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("image", "image");
  addOutput("tensor", "tensor");
}

PhImageToTensorNode::~PhImageToTensorNode() = default;

int PhImageToTensorNode::channels() const { return _impl->channels; }
void PhImageToTensorNode::setChannels(int channels) {
  const int c = channels == 1 ? 1 : 3;
  if (_impl->channels == c)
    return;
  _impl->channels = c;
  notifyPropertyChanged("channels");
}

PhTensorLayout PhImageToTensorNode::layout() const { return _impl->layout; }
void PhImageToTensorNode::setLayout(PhTensorLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  notifyPropertyChanged("layout");
}

float PhImageToTensorNode::mean() const { return _impl->mean; }
void PhImageToTensorNode::setMean(float mean) {
  if (_impl->mean == mean)
    return;
  _impl->mean = mean;
  notifyPropertyChanged("mean");
}

float PhImageToTensorNode::std() const { return _impl->std; }
void PhImageToTensorNode::setStd(float std) {
  if (_impl->std == std)
    return;
  _impl->std = std;
  notifyPropertyChanged("std");
}

void PhImageToTensorNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();
  std::shared_ptr<PhTensor> out;
  if (src) {
    PhTensorOps::ImageToTensorParams params;
    params.channels = _impl->channels;
    params.layout = _impl->layout;
    params.mean = _impl->mean;
    params.std = _impl->std;
    out = PhTensorOps::imageToTensor(*src, params);
  }
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhImageToTensorNode>("ImageToTensorNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      .begin_enum<PhTensorLayout>("TensorLayout")
      .value("NCHW", PhTensorLayout::NCHW)
      .value("NHWC", PhTensorLayout::NHWC)
      .end_enum()
      .property(
          "channels", [](const PhImageToTensorNode &n) { return n.channels(); },
          [](PhImageToTensorNode &n, int v) { n.setChannels(v); })
      .property(
          "layout",
          [](const PhImageToTensorNode &n) {
            return static_cast<int>(n.layout());
          },
          [](PhImageToTensorNode &n, int v) {
            n.setLayout(static_cast<PhTensorLayout>(v));
          })
      .meta(PhMeta::Enum, "TensorLayout")
      .property(
          "mean", [](const PhImageToTensorNode &n) { return n.mean(); },
          [](PhImageToTensorNode &n, float v) { n.setMean(v); })
      .property(
          "std", [](const PhImageToTensorNode &n) { return n.std(); },
          [](PhImageToTensorNode &n, float v) { n.setStd(v); });
}
