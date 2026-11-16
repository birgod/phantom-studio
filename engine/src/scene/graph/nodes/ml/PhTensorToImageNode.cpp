#include "scene/graph/nodes/ml/PhTensorToImageNode.hpp"

#include "core/PhImage.hpp"
#include "core/PhTensorOps.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/graph/PhGraphPort.hpp"

struct PhTensorToImageNode::Impl {
  PhTensorLayout layout = PhTensorLayout::NCHW;
  float mean = 0.0f;
  float std = 1.0f;
};

PhTensorToImageNode::PhTensorToImageNode() : _impl(std::make_unique<Impl>()) {
  setName("Tensor To Image");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("tensor", "tensor");
  addOutput("image", "image");
}

PhTensorToImageNode::~PhTensorToImageNode() = default;

PhTensorLayout PhTensorToImageNode::layout() const { return _impl->layout; }
void PhTensorToImageNode::setLayout(PhTensorLayout layout) {
  if (_impl->layout == layout)
    return;
  _impl->layout = layout;
  notifyPropertyChanged("layout");
}

float PhTensorToImageNode::mean() const { return _impl->mean; }
void PhTensorToImageNode::setMean(float mean) {
  if (_impl->mean == mean)
    return;
  _impl->mean = mean;
  notifyPropertyChanged("mean");
}

float PhTensorToImageNode::std() const { return _impl->std; }
void PhTensorToImageNode::setStd(float std) {
  if (_impl->std == std)
    return;
  _impl->std = std;
  notifyPropertyChanged("std");
}

void PhTensorToImageNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhTensor> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhTensor>();
  std::shared_ptr<PhImage> out;
  if (src) {
    PhTensorOps::TensorToImageParams params;
    params.layout = _impl->layout;
    params.mean = _impl->mean;
    params.std = _impl->std;
    out = PhTensorOps::tensorToImage(*src, params);
  }
  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhTensorToImageNode>("TensorToImageNode")
      .module("SceneGraph")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "ML")
      // Declared by PhImageToTensorNode; one enum type has one PhEnumInfo, so
      // repeating the values here appended them to that same enum.
      .property(
          "layout",
          [](const PhTensorToImageNode &n) {
            return static_cast<int>(n.layout());
          },
          [](PhTensorToImageNode &n, int v) {
            n.setLayout(static_cast<PhTensorLayout>(v));
          })
      .meta(PhMeta::Enum, "TensorLayout")
      .property(
          "mean", [](const PhTensorToImageNode &n) { return n.mean(); },
          [](PhTensorToImageNode &n, float v) { n.setMean(v); })
      .property(
          "std", [](const PhTensorToImageNode &n) { return n.std(); },
          [](PhTensorToImageNode &n, float v) { n.setStd(v); });
}
