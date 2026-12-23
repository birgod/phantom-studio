#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>

class PhAudioClipResource;

// A sound as it would be where a recording was made: a hall, a loudspeaker, a
// bucket. The recording, an impulse response, is of a clap or a click there.
class PH_API PhSignalConvolutionNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalConvolutionNode();
  ~PhSignalConvolutionNode() override;

  PhRef<PhAudioClipResource> impulse() const;
  void setImpulse(PhRef<PhAudioClipResource> impulse);
  // Whether the recording is made as loud as any other, whatever its level.
  bool normalize() const;
  void setNormalize(bool normalize);
  float mix() const { return setting(0); }
  void setMix(float mix) { setSetting(0, mix, 0.0f, 1.0f, "mix"); }
  float level() const { return setting(1); }
  void setLevel(float decibels) {
    setSetting(1, decibels, -60.0f, 24.0f, "level");
  }

  PhDiagnostic status() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int port, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};
