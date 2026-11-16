#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>

// Analysis node: measures the loudness of an incoming PhAudioBuffer block and
// emits RMS and peak as numbers (0..1), suitable for driving reactive visuals.
// Peak decays smoothly across ticks so a meter falls back instead of flicking.
class PH_API PhAudioLevelNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioLevelNode();
  ~PhAudioLevelNode() override;

  float decay() const;
  void setDecay(float decay);

  void process() override;
};
