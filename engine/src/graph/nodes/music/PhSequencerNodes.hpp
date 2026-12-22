#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/nodes/music/PhRhythmNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// A note every step, and another on the first of a bar.
class PH_API PhMetronomeNode : public PhRhythmNode {
public:
  PhMetronomeNode();

  int note() const { return static_cast<int>(setting(kOwn)); }
  void setNote(int note) {
    setSetting(kOwn, static_cast<float>(note), 0.0f, 127.0f, "note");
  }
  int barNote() const { return static_cast<int>(setting(kOwn + 1)); }
  void setBarNote(int note) {
    setSetting(kOwn + 1, static_cast<float>(note), 0.0f, 127.0f, "barNote");
  }
  float velocity() const { return setting(kOwn + 2); }
  void setVelocity(float velocity) {
    setSetting(kOwn + 2, velocity, 0.0f, 1.0f, "velocity");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

// A written pattern (phParseSteps), over and over. A half-typed one goes on
// with the last that could be read.
class PH_API PhStepSequencerNode : public PhRhythmNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhStepSequencerNode();
  ~PhStepSequencerNode() override;

  const std::string &steps() const;
  void setSteps(const std::string &steps);
  int transpose() const { return static_cast<int>(setting(kOwn)); }
  void setTranspose(int semitones) {
    setSetting(kOwn, static_cast<float>(semitones), -127.0f, 127.0f,
               "transpose");
  }
  // Which step sounds, from 0; -1 while nothing does.
  int step() const;
  PhDiagnostic status() const;

  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};

// So many hits spread as evenly over so many steps as they go: 3 in 8 is a
// tresillo, 5 in 8 a cinquillo.
class PH_API PhEuclideanRhythmNode : public PhRhythmNode {
public:
  PhEuclideanRhythmNode();

  int steps() const { return static_cast<int>(setting(kOwn)); }
  void setSteps(int steps) {
    setSetting(kOwn, static_cast<float>(steps), 1.0f, 64.0f, "steps");
  }
  int hits() const { return static_cast<int>(setting(kOwn + 1)); }
  void setHits(int hits) {
    setSetting(kOwn + 1, static_cast<float>(hits), 0.0f, 64.0f, "hits");
  }
  int rotation() const { return static_cast<int>(setting(kOwn + 2)); }
  void setRotation(int steps) {
    setSetting(kOwn + 2, static_cast<float>(steps), -64.0f, 64.0f, "rotation");
  }
  int note() const { return static_cast<int>(setting(kOwn + 3)); }
  void setNote(int note) {
    setSetting(kOwn + 3, static_cast<float>(note), 0.0f, 127.0f, "note");
  }
  float velocity() const { return setting(kOwn + 4); }
  void setVelocity(float velocity) {
    setSetting(kOwn + 4, velocity, 0.0f, 1.0f, "velocity");
  }
  float chance() const { return setting(kOwn + 5); }
  void setChance(float chance) {
    setSetting(kOwn + 5, chance, 0.0f, 1.0f, "chance");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};

enum class PhArpeggioOrder { Up, Down, UpDown, AsPlayed, Random, Chord };

// The notes that are held, one after the other, or together, in time.
class PH_API PhArpeggiatorNode : public PhRhythmNode {
public:
  PhArpeggiatorNode();

  PhArpeggioOrder order() const {
    return static_cast<PhArpeggioOrder>(static_cast<int>(setting(kOwn)));
  }
  void setOrder(PhArpeggioOrder order) {
    setSetting(kOwn, static_cast<float>(order), 0.0f, 5.0f, "order");
  }
  int octaves() const { return static_cast<int>(setting(kOwn + 1)); }
  void setOctaves(int octaves) {
    setSetting(kOwn + 1, static_cast<float>(octaves), 1.0f, 8.0f, "octaves");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
};
