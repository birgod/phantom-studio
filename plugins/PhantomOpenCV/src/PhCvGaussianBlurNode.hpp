#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>

// OpenCV Gaussian blur over the input image.
class PhCvGaussianBlurNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvGaussianBlurNode();
  ~PhCvGaussianBlurNode() override;

  int kernelSize() const;
  void setKernelSize(int kernelSize);
  double sigma() const;
  void setSigma(double sigma);

  void process() override;
};
