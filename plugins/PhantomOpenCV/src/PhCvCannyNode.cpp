#include "PhCvCannyNode.hpp"

#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhCvImage.hpp"

#include <opencv2/imgproc.hpp>

namespace {
// Reduce an RGBA/RGB/gray Mat to a single grayscale channel.
cv::Mat toGray(const cv::Mat &mat) {
  if (mat.channels() == 1)
    return mat;
  cv::Mat gray;
  cv::cvtColor(mat, gray,
               mat.channels() == 4 ? cv::COLOR_RGBA2GRAY : cv::COLOR_RGB2GRAY);
  return gray;
}
} // namespace

struct PhCvCannyNode::Impl {
  double threshold1 = 100.0;
  double threshold2 = 200.0;
};

PhCvCannyNode::PhCvCannyNode() : _impl(std::make_unique<Impl>()) {
  setName("CV Canny");
  addInput("image", "image");
  addOutput("image", "image");
}

PhCvCannyNode::~PhCvCannyNode() = default;

double PhCvCannyNode::threshold1() const { return _impl->threshold1; }
void PhCvCannyNode::setThreshold1(double threshold1) {
  if (_impl->threshold1 == threshold1)
    return;
  _impl->threshold1 = threshold1;
  notifyPropertyChanged("threshold1");
}

double PhCvCannyNode::threshold2() const { return _impl->threshold2; }
void PhCvCannyNode::setThreshold2(double threshold2) {
  if (_impl->threshold2 == threshold2)
    return;
  _impl->threshold2 = threshold2;
  notifyPropertyChanged("threshold2");
}

void PhCvCannyNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  std::shared_ptr<PhImage> out;
  cv::Mat mat = src ? PhCv::toMat(*src) : cv::Mat();
  if (!mat.empty()) {
    cv::Mat edges;
    cv::Canny(toGray(mat), edges, _impl->threshold1, _impl->threshold2);
    out = PhCv::toImage(edges);
  }

  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhCvCannyNode>("CvCannyNode")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property(
          "threshold1", [](const PhCvCannyNode &n) { return n.threshold1(); },
          [](PhCvCannyNode &n, double v) { n.setThreshold1(v); })
      .property(
          "threshold2", [](const PhCvCannyNode &n) { return n.threshold2(); },
          [](PhCvCannyNode &n, double v) { n.setThreshold2(v); });
}
