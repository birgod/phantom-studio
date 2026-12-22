#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Where sound comes back to the graph, once a frame. Both listen: they run with
// nothing of theirs wired on.

// A signal as numbers of the graph: what it is just now, how loud it is, and
// how high it went since the last frame.
class PH_API PhSignalToValueNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalToValueNode();
  ~PhSignalToValueNode() override;

  float window() const { return setting(0); }
  void setWindow(float seconds) {
    setSetting(0, seconds, 0.001f, 10.0f, "window");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
};

// Fires when a signal rises above a threshold, and when it falls back below.
// Every crossing is seen, however short; what happened between two frames is
// one pulse.
class PH_API PhSignalThresholdNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalThresholdNode();
  ~PhSignalThresholdNode() override;

  float threshold() const { return setting(0); }
  void setThreshold(float level) {
    setSetting(0, level, -1e6f, 1e6f, "threshold");
  }
  float hysteresis() const { return setting(1); }
  void setHysteresis(float level) {
    setSetting(1, level, 0.0f, 1e6f, "hysteresis");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
};
