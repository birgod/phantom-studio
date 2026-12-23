#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What turns a sound down by how loud one is. A Compressor and a Noise Gate can
// follow another than the one they turn down: whatever is wired to `key`.

// Turns down what is louder than the threshold, so that loud and quiet are
// nearer to each other. With a kick drum at `key`, everything else makes way
// for it.
class PH_API PhSignalCompressorNode : public PhSignalSettingsNode {
public:
  PhSignalCompressorNode();

  float threshold() const { return setting(0); }
  void setThreshold(float decibels) {
    setSetting(0, decibels, -80.0f, 0.0f, "threshold");
  }
  float ratio() const { return setting(1); }
  void setRatio(float ratio) { setSetting(1, ratio, 1.0f, 100.0f, "ratio"); }
  float knee() const { return setting(2); }
  void setKnee(float decibels) { setSetting(2, decibels, 0.0f, 40.0f, "knee"); }
  float attack() const { return setting(3); }
  void setAttack(float seconds) {
    setSetting(3, seconds, 0.0f, 1.0f, "attack");
  }
  float release() const { return setting(4); }
  void setRelease(float seconds) {
    setSetting(4, seconds, 0.001f, 5.0f, "release");
  }
  float makeup() const { return setting(5); }
  void setMakeup(float decibels) {
    setSetting(5, decibels, -24.0f, 48.0f, "makeup");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// Lets nothing past the ceiling, whatever comes in. It looks 5 ms ahead, so it
// is already down when a peak arrives, and everything is that much later.
class PH_API PhSignalLimiterNode : public PhSignalSettingsNode {
public:
  PhSignalLimiterNode();

  float ceiling() const { return setting(0); }
  void setCeiling(float decibels) {
    setSetting(0, decibels, -60.0f, 0.0f, "ceiling");
  }
  float release() const { return setting(1); }
  void setRelease(float seconds) {
    setSetting(1, seconds, 0.001f, 5.0f, "release");
  }

  int latency(const PhAudioProcessSetup &setup) const override;
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// Shuts out what is quieter than the threshold: the hum between two words.
class PH_API PhSignalNoiseGateNode : public PhSignalSettingsNode {
public:
  PhSignalNoiseGateNode();

  float threshold() const { return setting(0); }
  void setThreshold(float decibels) {
    setSetting(0, decibels, -100.0f, 0.0f, "threshold");
  }
  float hysteresis() const { return setting(1); }
  void setHysteresis(float decibels) {
    setSetting(1, decibels, 0.0f, 40.0f, "hysteresis");
  }
  float range() const { return setting(2); }
  void setRange(float decibels) {
    setSetting(2, decibels, -120.0f, 0.0f, "range");
  }
  float attack() const { return setting(3); }
  void setAttack(float seconds) {
    setSetting(3, seconds, 0.0f, 1.0f, "attack");
  }
  float hold() const { return setting(4); }
  void setHold(float seconds) { setSetting(4, seconds, 0.0f, 5.0f, "hold"); }
  float release() const { return setting(5); }
  void setRelease(float seconds) {
    setSetting(5, seconds, 0.001f, 5.0f, "release");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// As loud as is wanted, whatever comes in: turned up or down by the loudest
// there has been so far. It is never louder than that, and once it has heard
// the loudest part it changes nothing any more.
class PH_API PhSignalNormalizeNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalNormalizeNode();
  ~PhSignalNormalizeNode() override;

  float level() const { return setting(0); }
  void setLevel(float decibels) {
    setSetting(0, decibels, -60.0f, 0.0f, "level");
  }
  // No further up than this: silence has a hum in it.
  float most() const { return setting(1); }
  void setMost(float decibels) { setSetting(1, decibels, 0.0f, 80.0f, "most"); }
  // 0 never forgets how loud it was, until it is told to.
  float release() const { return setting(2); }
  void setRelease(float seconds) {
    setSetting(2, seconds, 0.0f, 600.0f, "release");
  }

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
