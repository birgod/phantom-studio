#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

// What is driven by a ramp: a signal that goes from 0 to 1, or back, over and
// over as a Phasor's, or once.

// The time within a ramp rather than how far it is: how many seconds ago it
// began, and in how many it will be through if it goes on as fast. For what has
// to last as long however fast the ramp is.
class PH_API PhSignalRampTimeNode : public PhSignalGraphNode {
public:
  PhSignalRampTimeNode();

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// A ramp that is bent: slow at first and then faster, or the other way round.
// It still goes from 0 to 1.
class PH_API PhSignalBendRampNode : public PhSignalSettingsNode {
public:
  PhSignalBendRampNode();

  float bend() const { return setting(0); }
  void setBend(float bend) { setSetting(0, bend, -1.0f, 1.0f, "bend"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
};

enum class PhSignalParticleEdge {
  Bounce, // back the way it came
  Wrap,   // in again from the other side
  Stay,   // at the edge
  End,    // its life is over
};

// Somewhere that drifts about by chance, for as long as a ramp lasts: another
// begins with every ramp. One for each channel of the ramp, so that a Phasor of
// many channels makes as many of them.
class PH_API PhSignalParticleNode : public PhSignalSettingsNode {
private:
  int _seed = 0;

public:
  PhSignalParticleNode();

  float minimum() const { return setting(0); }
  void setMinimum(float value) { setSetting(0, value, -1e6f, 1e6f, "minimum"); }
  float maximum() const { return setting(1); }
  void setMaximum(float value) { setSetting(1, value, -1e6f, 1e6f, "maximum"); }
  // Where it begins, and as much to either side of it.
  float start() const { return setting(2); }
  void setStart(float value) { setSetting(2, value, -1e6f, 1e6f, "start"); }
  float startSpread() const { return setting(3); }
  void setStartSpread(float value) {
    setSetting(3, value, 0.0f, 1e6f, "startSpread");
  }
  // How far it goes in a second, below 0 down.
  float speed() const { return setting(4); }
  void setSpeed(float value) { setSetting(4, value, -1e6f, 1e6f, "speed"); }
  float speedSpread() const { return setting(5); }
  void setSpeedSpread(float value) {
    setSetting(5, value, 0.0f, 1e6f, "speedSpread");
  }
  // It has another speed every so many seconds; 0 keeps the one it has.
  float interval() const { return setting(6); }
  void setInterval(float seconds) {
    setSetting(6, seconds, 0.0f, 3600.0f, "interval");
  }
  PhSignalParticleEdge edge() const {
    return static_cast<PhSignalParticleEdge>(static_cast<int>(setting(7)));
  }
  void setEdge(PhSignalParticleEdge edge) {
    setSetting(7, static_cast<float>(edge), 0.0f, 3.0f, "edge");
  }
  int seed() const { return _seed; }
  void setSeed(int seed);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};
