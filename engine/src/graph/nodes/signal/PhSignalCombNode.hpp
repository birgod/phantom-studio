#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

enum class PhSignalCombType {
  Feedback,    // rings on: each repeat has the next
  Feedforward, // one repeat, which cancels some frequencies
  AllPass,     // rings on, with every frequency as loud as it was
};

// The sound with itself a little later: a short echo that is heard as a tone.
// What a flanger, a plucked string and a reverb are made of. Unlike a loop with
// a Delay Line in it, it can be as short as a sample.
class PH_API PhSignalCombNode : public PhSignalSettingsNode {
private:
  PhSignalCombType _combType = PhSignalCombType::Feedback;

public:
  PhSignalCombNode();

  PhSignalCombType combType() const { return _combType; }
  void setCombType(PhSignalCombType combType);
  float time() const { return setting(0); }
  void setTime(float seconds) { setSetting(0, seconds, 0.0f, 1.0f, "time"); }
  float gain() const { return setting(1); }
  void setGain(float gain) { setSetting(1, gain, -0.999f, 0.999f, "gain"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};
