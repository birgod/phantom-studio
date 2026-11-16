#include "PhCvGaussianBlurNode.hpp"

#include <core/PhImage.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhCvImage.hpp"

#include <opencv2/imgproc.hpp>

struct PhCvGaussianBlurNode::Impl {
  int kernelSize = 5;
  double sigma = 0.0; // 0 = derived from kernel size
};

PhCvGaussianBlurNode::PhCvGaussianBlurNode() : _impl(std::make_unique<Impl>()) {
  setName("CV Gaussian Blur");
  addInput("image", "image");
  addOutput("image", "image");
}

PhCvGaussianBlurNode::~PhCvGaussianBlurNode() = default;

int PhCvGaussianBlurNode::kernelSize() const { return _impl->kernelSize; }
void PhCvGaussianBlurNode::setKernelSize(int kernelSize) {
  if (_impl->kernelSize == kernelSize)
    return;
  _impl->kernelSize = kernelSize;
  notifyPropertyChanged("kernelSize");
}

double PhCvGaussianBlurNode::sigma() const { return _impl->sigma; }
void PhCvGaussianBlurNode::setSigma(double sigma) {
  if (_impl->sigma == sigma)
    return;
  _impl->sigma = sigma;
  notifyPropertyChanged("sigma");
}

void PhCvGaussianBlurNode::process() {
  auto ins = getInputs();
  auto outs = getOutputs();
  std::shared_ptr<PhImage> src =
      ins.empty() ? nullptr : ins[0]->value().getAs<PhImage>();

  std::shared_ptr<PhImage> out;
  cv::Mat mat = src ? PhCv::toMat(*src) : cv::Mat();
  if (!mat.empty()) {
    // Kernel must be positive and odd.
    int k = _impl->kernelSize < 1 ? 1 : _impl->kernelSize;
    if (k % 2 == 0)
      ++k;
    cv::Mat dst;
    cv::GaussianBlur(mat, dst, cv::Size(k, k), _impl->sigma);
    out = PhCv::toImage(dst);
  }

  if (!outs.empty())
    outs[0]->setValue(out ? PhVariant(out) : PhVariant());
}

PH_REGISTRATION {
  PhType<PhCvGaussianBlurNode>("CvGaussianBlurNode")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhGraphNode>()
      .type_meta(PhMeta::Category, "CV")
      .property(
          "kernelSize",
          [](const PhCvGaussianBlurNode &n) { return n.kernelSize(); },
          [](PhCvGaussianBlurNode &n, int v) { n.setKernelSize(v); })
      .property(
          "sigma", [](const PhCvGaussianBlurNode &n) { return n.sigma(); },
          [](PhCvGaussianBlurNode &n, double v) { n.setSigma(v); });
}
