#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// Notes for an instrument that bends and presses each by itself (MPE): each on
// a channel of its own, from 2 on, and what is of all of them on the first.
//
// What bends a note is what bends the channel it comes on: two notes that are
// to be bent apart come on two channels. The pressure on one key is that one's
// anyway.
class PH_API PhExpressiveNotesNode : public PhSignalSettingsNode {
public:
  static constexpr int kMostVoices = 15;

  PhExpressiveNotesNode();

  // How many channels there are for notes. One more than that share.
  int voices() const { return static_cast<int>(setting(0)); }
  void setVoices(int count) {
    setSetting(0, static_cast<float>(count), 1.0f,
               static_cast<float>(kMostVoices), "voices");
  }
  // How many semitones the wheel that comes in is; the one that goes out is 48.
  float bendRange() const { return setting(1); }
  void setBendRange(float semitones) {
    setSetting(1, semitones, 0.0f, 96.0f, "bendRange");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
