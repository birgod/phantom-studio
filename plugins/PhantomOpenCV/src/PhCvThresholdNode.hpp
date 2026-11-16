#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>

// OpenCV binary threshold on the grayscale of the input. Outputs R8.
class PhCvThresholdNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCvThresholdNode();
  ~PhCvThresholdNode() override;

  double threshold() const;
  void setThreshold(double threshold);
  double maxValue() const;
  void setMaxValue(double maxValue);

  void process() override;
};
