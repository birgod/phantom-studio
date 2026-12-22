#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What makes a sound rougher than it was.

enum class PhSignalDistortionShape {
  Soft, // rounds off towards the top
  Hard, // cuts off at the top
  Fold, // turns back down at the top, and up again
  Wrap, // comes in again from the other side
};

// Bends what is loud, which adds overtones: warm, harsh or metallic by the
// shape it is bent to.
class PH_API PhSignalDistortionNode : public PhSignalSettingsNode {
private:
  PhSignalDistortionShape _shape = PhSignalDistortionShape::Soft;

public:
  PhSignalDistortionNode();

  PhSignalDistortionShape shape() const { return _shape; }
  void setShape(PhSignalDistortionShape shape);
  float drive() const { return setting(0); }
  void setDrive(float decibels) {
    setSetting(0, decibels, -24.0f, 60.0f, "drive");
  }
  float level() const { return setting(1); }
  void setLevel(float decibels) {
    setSetting(1, decibels, -60.0f, 24.0f, "level");
  }
  float mix() const { return setting(2); }
  void setMix(float mix) { setSetting(2, mix, 0.0f, 1.0f, "mix"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};

// Fewer steps and fewer samples: an old sampler, a toy.
class PH_API PhSignalBitcrusherNode : public PhSignalSettingsNode {
public:
  PhSignalBitcrusherNode();

  float bits() const { return setting(0); }
  void setBits(float bits) { setSetting(0, bits, 1.0f, 24.0f, "bits"); }
  float rate() const { return setting(1); }
  void setRate(float hz) { setSetting(1, hz, 20.0f, 192000.0f, "rate"); }
  float mix() const { return setting(2); }
  void setMix(float mix) { setSetting(2, mix, 0.0f, 1.0f, "mix"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
