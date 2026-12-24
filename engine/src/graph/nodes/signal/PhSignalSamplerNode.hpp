#pragma once

#include "audio/dsp/PhAudioSampler.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhAudioClipResource;
class PhSampledInstrumentResource;
class PhSampleZoneResource;

// Notes played with recordings, another for each key: the pads of a drum kit,
// the words of a voice, an instrument. What it plays is all there is of three:
//
//   clips       one a key, from the first key up: nothing more to set
//   zones       Sample Zone assets, each with its keys, its loudness, its loop
//   instrument  an .sfz file
class PH_API PhSignalSamplerNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalSamplerNode();
  ~PhSignalSamplerNode() override;

  const std::vector<std::shared_ptr<PhAudioClipResource>> &clips() const;
  void setClips(const std::vector<std::shared_ptr<PhAudioClipResource>> &clips);
  int firstKey() const;
  void setFirstKey(int key);
  int keyStep() const;
  void setKeyStep(int keys);
  // The keys between them, and beyond them, have the nearest one, higher or
  // lower than it was recorded.
  bool fillKeys() const;
  void setFillKeys(bool fill);
  PhSamplePlay play() const;
  void setPlay(PhSamplePlay play);

  const std::vector<std::shared_ptr<PhSampleZoneResource>> &zones() const;
  void
  setZones(const std::vector<std::shared_ptr<PhSampleZoneResource>> &zones);
  PhRef<PhSampledInstrumentResource> instrument() const;
  void setInstrument(PhRef<PhSampledInstrumentResource> instrument);

  float volume() const { return setting(0); }
  void setVolume(float decibels) {
    setSetting(0, decibels, -60.0f, 24.0f, "volume");
  }
  float pitch() const { return setting(1); }
  void setPitch(float semitones) {
    setSetting(1, semitones, -48.0f, 48.0f, "pitch");
  }
  float attack() const { return setting(2); }
  void setAttack(float seconds) {
    setSetting(2, seconds, 0.0f, 60.0f, "attack");
  }
  float decay() const { return setting(3); }
  void setDecay(float seconds) { setSetting(3, seconds, 0.0f, 60.0f, "decay"); }
  float sustain() const { return setting(4); }
  void setSustain(float level) { setSetting(4, level, 0.0f, 1.0f, "sustain"); }
  float release() const { return setting(5); }
  void setRelease(float seconds) {
    setSetting(5, seconds, 0.0f, 60.0f, "release");
  }
  // How much louder a note is for being played harder: 0 is not at all.
  float velocity() const { return setting(6); }
  void setVelocity(float amount) {
    setSetting(6, amount, 0.0f, 1.0f, "velocity");
  }
  float bendRange() const { return setting(7); }
  void setBendRange(float semitones) {
    setSetting(7, semitones, 0.0f, 96.0f, "bendRange");
  }
  int voices() const { return static_cast<int>(setting(8)); }
  void setVoices(int voices) {
    setSetting(8, static_cast<float>(voices), 1.0f,
               static_cast<float>(PhAudioSampler::kMostVoices), "voices");
  }

  // What plays them as they are now. Null when there is nothing to play.
  std::shared_ptr<const PhSampleMap> map() const;
  PhDiagnostic status() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int, int) const override { return 2; }
  uint64_t processorSignature() const override;
};
