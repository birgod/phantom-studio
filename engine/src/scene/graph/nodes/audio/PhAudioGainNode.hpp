#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Processing node: scales an incoming PhAudioBuffer block by a linear gain and
// emits a new block (audio -> audio). Graph-rate block processing, not the
// realtime output path.
class PH_API PhAudioGainNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioGainNode();
  ~PhAudioGainNode() override;

  float gain() const;
  void setGain(float gain);

  void process() override;
};
