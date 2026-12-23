#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <graph/PhSignalSettingsNode.hpp>

#include <memory>
#include <string>

class PhSoundFont;
class PhSoundFontResource;

// The notes of a graph, played with the recordings of a SoundFont.
class PhSoundFontPlayerNode : public PhSignalSettingsNode {
private:
  PhRef<PhSoundFontResource> _soundFont;

  std::shared_ptr<const PhSoundFont> font() const;

public:
  PhSoundFontPlayerNode();
  ~PhSoundFontPlayerNode() override;

  PhRef<PhSoundFontResource> soundFont() const;
  void setSoundFont(PhRef<PhSoundFontResource> soundFont);

  int bank() const { return static_cast<int>(setting(0)); }
  void setBank(int bank);
  int program() const { return static_cast<int>(setting(1)); }
  void setProgram(int program);
  // The two in one, "0:24", as they are chosen from a list.
  std::string sound() const;
  void setSound(const std::string &sound);
  std::string soundOptions() const;

  float volume() const { return setting(2); }
  void setVolume(float decibels) {
    setSetting(2, decibels, -60.0f, 24.0f, "volume");
  }
  float bendRange() const { return setting(3); }
  void setBendRange(float semitones) {
    setSetting(3, semitones, 0.0f, 96.0f, "bendRange");
  }
  // Each channel has a sound of its own, that the notes choose, and channel 10
  // drums: a MIDI file.
  bool byChannel() const { return setting(4) != 0.0f; }
  void setByChannel(bool byChannel) {
    setSetting(4, byChannel ? 1.0f : 0.0f, 0.0f, 1.0f, "byChannel");
  }
  bool oneSound() const { return !byChannel(); }

  PhDiagnostic status() const;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int, int) const override { return 2; }
  uint64_t processorSignature() const override;
};
