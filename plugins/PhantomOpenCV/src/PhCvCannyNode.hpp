#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>

// OpenCV Canny edge detection. Outputs a single-channel (R8) edge image.
class PhCvCannyNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvCannyNode();
  ~PhCvCannyNode() override;

  double threshold1() const;
  void setThreshold1(double threshold1);
  double threshold2() const;
  void setThreshold2(double threshold2);

  void process() override;
};
