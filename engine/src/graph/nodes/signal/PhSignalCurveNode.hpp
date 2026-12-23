#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

// A drawn curve as a signal: an envelope of any shape, a sweep of a filter, a
// rhythm of loudness.
//
// It is gone through once, from 0 to 1 across, in `duration`, when the gate
// opens. While the gate stays open it waits at `hold`, or with `loop` goes back
// from there to its beginning; the rest is how it ends. Opened again, or closed
// before it got to `hold`, it goes on from the height it is at. A pulse at
// `trigger` goes through it from one end to the other.
//
// With a signal at `at` it is a shape instead: its height there.
class PH_API PhSignalCurveNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalCurveNode();
  ~PhSignalCurveNode() override;

  // Its keys from 0 to 1 across, and as high as they are.
  const PhAnimationChannel &curve() const;
  void setCurve(const PhAnimationChannel &curve);
  float duration() const { return setting(0); }
  void setDuration(float seconds) {
    setSetting(0, seconds, 0.001f, 3600.0f, "duration");
  }
  float hold() const { return setting(1); }
  void setHold(float place) { setSetting(1, place, 0.0f, 1.0f, "hold"); }
  bool loop() const { return setting(2) != 0.0f; }
  void setLoop(bool loop) {
    setSetting(2, loop ? 1.0f : 0.0f, 0.0f, 1.0f, "loop");
  }
  bool held() const { return setting(3) != 0.0f; }
  void setHeld(bool held) {
    setSetting(3, held ? 1.0f : 0.0f, 0.0f, 1.0f, "held");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
};
