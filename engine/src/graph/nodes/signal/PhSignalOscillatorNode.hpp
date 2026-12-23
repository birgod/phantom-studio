#pragma once

#include "graph/PhSignalGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// The waveform an oscillator produces. Spelled out rather than left to a
// number so a patch reads as what it sounds like.
enum class PhSignalWaveform {
  Sine,
  Triangle,
  Sawtooth,
  Square,
};

// Makes a tone. What comes in at `fm` is added to the frequency, in hertz, and
// at `pm` to the phase, in turns.
class PH_API PhSignalOscillatorNode : public PhSignalGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalOscillatorNode();
  ~PhSignalOscillatorNode() override;

  PhSignalWaveform waveform() const;
  void setWaveform(PhSignalWaveform waveform);
  float frequency() const;
  void setFrequency(float hz);
  // How much of a period a square is up.
  float pulseWidth() const;
  void setPulseWidth(float width);
  float amplitude() const;
  void setAmplitude(float amplitude);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  std::shared_ptr<const PhAudioParameters> parameters() const override;
  uint64_t processorSignature() const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
};
