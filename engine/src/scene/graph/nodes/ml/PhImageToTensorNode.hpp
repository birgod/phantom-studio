#pragma once

#include "core/PhTensor.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Converts an input image into a Float32 tensor (the ML model feed). Channels,
// layout and (channel-broadcast) normalization are configurable.
class PH_API PhImageToTensorNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhImageToTensorNode();
  ~PhImageToTensorNode() override;

  int channels() const;
  void setChannels(int channels);
  PhTensorLayout layout() const;
  void setLayout(PhTensorLayout layout);
  float mean() const;
  void setMean(float mean);
  float std() const;
  void setStd(float std);

  void process() override;
};
