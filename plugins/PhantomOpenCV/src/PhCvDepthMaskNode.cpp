#include "PhCvDepthMaskNode.hpp"

#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhCvImage.hpp"
#include "PhCvSensor.hpp"

#include <algorithm>

#include <opencv2/imgproc.hpp>

struct PhCvDepthMaskNode::Impl {
  float minDepth = 0.3f;
  float maxDepth = 1.0f;
  bool cleanup = true;
};

PhCvDepthMaskNode::PhCvDepthMaskNode() : _impl(std::make_unique<Impl>()) {
  setName("CV Depth Mask");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("depth", "image");
  addOutput("mask", "image");
}

PhCvDepthMaskNode::~PhCvDepthMaskNode() = default;

float PhCvDepthMaskNode::minDepth() const { return _impl->minDepth; }
void PhCvDepthMaskNode::setMinDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->minDepth == metres)
    return;
  _impl->minDepth = metres;
  notifyPropertyChanged("minDepth");
}

float PhCvDepthMaskNode::maxDepth() const { return _impl->maxDepth; }
void PhCvDepthMaskNode::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->maxDepth == metres)
    return;
  _impl->maxDepth = metres;
  notifyPropertyChanged("maxDepth");
}

bool PhCvDepthMaskNode::cleanup() const { return _impl->cleanup; }
void PhCvDepthMaskNode::setCleanup(bool cleanup) {
  if (_impl->cleanup == cleanup)
    return;
  _impl->cleanup = cleanup;
  notifyPropertyChanged("cleanup");
}

void PhCvDepthMaskNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> depth =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  std::shared_ptr<PhImage> out;
  cv::Mat mat = depth ? PhCv::depthToMat(*depth) : cv::Mat();
  if (!mat.empty()) {
    // A zero reading is "no reading", so the band never starts at zero.
    const double lo = std::max(_impl->minDepth, 1e-6f);
    cv::Mat mask;
    cv::inRange(mat, cv::Scalar(lo), cv::Scalar(_impl->maxDepth), mask);
    if (_impl->cleanup)
      cv::morphologyEx(mask, mask, cv::MORPH_OPEN,
                       cv::getStructuringElement(cv::MORPH_ELLIPSE, {3, 3}));
    out = PhCv::toImage(mask);
  }

  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhCvDepthMaskNode>("CvDepthMaskNode")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property("minDepth", &PhCvDepthMaskNode::minDepth,
                &PhCvDepthMaskNode::setMinDepth)
      .property("maxDepth", &PhCvDepthMaskNode::maxDepth,
                &PhCvDepthMaskNode::setMaxDepth)
      .property("cleanup", &PhCvDepthMaskNode::cleanup,
                &PhCvDepthMaskNode::setCleanup);
}
