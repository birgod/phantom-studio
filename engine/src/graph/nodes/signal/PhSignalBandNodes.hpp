#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>
#include <vector>

// Sound taken apart by frequency (PhAudioCrossover), so that something can be
// done to one part of it and not to the rest.

// What is below a frequency and what is above it, each at a pin of its own.
// Added up again they are as loud as what came in.
class PH_API PhSignalCrossoverNode : public PhSignalSettingsNode {
public:
  PhSignalCrossoverNode();

  float frequency() const { return setting(0); }
  void setFrequency(float hz) {
    setSetting(0, hz, 10.0f, 24000.0f, "frequency");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// One of the parts a sound is taken into, and how that is turned down.
struct PH_API PhSignalCompressorBand {
  float upTo = 20000.0f; // hertz; the last one goes to the end
  float threshold = -24.0f;
  float ratio = 3.0f;
  float attack = 0.01f;
  float release = 0.15f;
  float makeup = 0.0f;

  bool operator==(const PhSignalCompressorBand &) const = default;
};

// A compressor for each part of a sound: a loud kick drum does not pull the
// voices down with it.
class PH_API PhSignalMultibandCompressorNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalMultibandCompressorNode();
  ~PhSignalMultibandCompressorNode() override;

  // The lowest first, 6 at the most.
  const std::vector<PhSignalCompressorBand> &bands() const;
  void setBands(const std::vector<PhSignalCompressorBand> &bands);
  float knee() const;
  void setKnee(float decibels);
  // The one that is heard alone, from 1, to set it by; 0 is all of them.
  int solo() const;
  void setSolo(int band);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  std::shared_ptr<const PhAudioParameters> parameters() const override;
  uint64_t processorSignature() const override;
};
