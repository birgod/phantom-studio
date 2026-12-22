#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Gives back what it was given, `time` seconds later. The time may be moved
// while it sounds: what is held is then read faster or slower, as tape is. What
// comes in at `modulation` is added to it, in seconds: a slow oscillator a few
// thousandths wide there is a chorus, or a flanger.
//
// It is also what lets a patch feed itself: an echo is a loop with a Delay Line
// and a gain below 1 in it, and whatever else is put in the loop colours each
// repeat. A loop goes round a block at a time, so in one the time is never
// shorter than a block (128 samples); elsewhere it may be nothing. What has to
// feed back faster than that is a group, with Delay in it, which goes a sample
// at a time.
class PH_API PhSignalDelayLineNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalDelayLineNode();
  ~PhSignalDelayLineNode() override;

  float time() const;
  void setTime(float seconds);
  // The longest `time` there is room for. Changing it empties the line.
  float maximumTime() const;
  void setMaximumTime(float seconds);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  std::shared_ptr<const PhAudioParameters> parameters() const override;
  uint64_t processorSignature() const override;
  bool canCloseLoop() const override { return true; }
  PhSignalLoopEnds
  createLoopEnds(const PhAudioProcessSetup &setup) const override;
};
