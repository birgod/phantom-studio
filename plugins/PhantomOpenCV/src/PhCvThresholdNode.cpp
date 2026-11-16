#include "PhCvThresholdNode.hpp"

#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhCvImage.hpp"

#include <opencv2/imgproc.hpp>

namespace {
cv::Mat toGray(const cv::Mat &mat) {
  if (mat.channels() == 1)
    return mat;
  cv::Mat gray;
  cv::cvtColor(mat, gray,
               mat.channels() == 4 ? cv::COLOR_RGBA2GRAY : cv::COLOR_RGB2GRAY);
  return gray;
}
} // namespace

struct PhCvThresholdNode::Impl {
  double threshold = 128.0;
  double maxValue = 255.0;
};

PhCvThresholdNode::PhCvThresholdNode() : _impl(std::make_unique<Impl>()) {
  setName("CV Threshold");
  addInput("image", "image");
  addOutput("image", "image");
}

PhCvThresholdNode::~PhCvThresholdNode() = default;

double PhCvThresholdNode::threshold() const { return _impl->threshold; }
void PhCvThresholdNode::setThreshold(double threshold) {
  if (_impl->threshold == threshold)
    return;
  _impl->threshold = threshold;
  notifyPropertyChanged("threshold");
}

double PhCvThresholdNode::maxValue() const { return _impl->maxValue; }
void PhCvThresholdNode::setMaxValue(double maxValue) {
  if (_impl->maxValue == maxValue)
    return;
  _impl->maxValue = maxValue;
  notifyPropertyChanged("maxValue");
}

void PhCvThresholdNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  std::shared_ptr<PhImage> out;
  cv::Mat mat = src ? PhCv::toMat(*src) : cv::Mat();
  if (!mat.empty()) {
    cv::Mat dst;
    cv::threshold(toGray(mat), dst, _impl->threshold, _impl->maxValue,
                  cv::THRESH_BINARY);
    out = PhCv::toImage(dst);
  }

  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhCvThresholdNode>("CvThresholdNode")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property(
          "threshold", [](const PhCvThresholdNode &n) { return n.threshold(); },
          [](PhCvThresholdNode &n, double v) { n.setThreshold(v); })
      .property(
          "maxValue", [](const PhCvThresholdNode &n) { return n.maxValue(); },
          [](PhCvThresholdNode &n, double v) { n.setMaxValue(v); });
}
