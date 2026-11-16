#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// ML bridge: converts a PhAudioBuffer block into a float PhTensor, the audio
// analog of PhImageToTensorNode. Feeds PhModelInferNode for sound
// classification / speech / embedding models.
//
//   planar = false -> shape [frames, channels] (interleaved, as stored)
//   planar = true  -> shape [channels, frames] (deinterleaved)
class PH_API PhAudioToTensorNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioToTensorNode();
  ~PhAudioToTensorNode() override;

  bool planar() const;
  void setPlanar(bool planar);

  void process() override;
};
