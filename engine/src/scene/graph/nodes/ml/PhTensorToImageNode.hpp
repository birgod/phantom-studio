#pragma once

#include "core/PhTensor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Converts a Float32 image-shaped tensor back into an image (model output ->
// viewable). Inverse of PhImageToTensorNode.
class PH_API PhTensorToImageNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTensorToImageNode();
  ~PhTensorToImageNode() override;

  PhTensorLayout layout() const;
  void setLayout(PhTensorLayout layout);
  float mean() const;
  void setMean(float mean);
  float std() const;
  void setStd(float std);

  void process() override;
};
