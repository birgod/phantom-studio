#pragma once

#include "audio/dsp/PhAudioNotes.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <initializer_list>
#include <memory>
#include <string>

struct PhMusicalLength;

/**
 * @brief A node that plays in time
 *
 * Every `every` of the music (PhMusicalClock) it may play something, on its own
 * sample. It is silent while the clock stands, and lets its notes go when the
 * clock stops.
 *
 * What it plays goes on through an edit of the patch: where it is follows from
 * the clock and not from what it has done.
 */
class PH_API PhRhythmNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  ~PhRhythmNode() override;

  // How long a step is (PhMusicalLength). One that cannot be read leaves the
  // last that could.
  const std::string &every() const;
  void setEvery(const std::string &every);
  std::string everyOptions() const;

  // How much of its step a note is held.
  float gate() const { return setting(kGate); }
  void setGate(float gate) { setSetting(kGate, gate, 0.01f, 1.0f, "gate"); }
  // How late every second step is, of a step.
  float swing() const { return setting(kSwing); }
  void setSwing(float swing) {
    setSetting(kSwing, swing, 0.0f, 0.75f, "swing");
  }

  // What a derived node's own settings come after.
  enum : size_t { kAmount, kUnit, kGate, kSwing, kOwn };

protected:
  // `own` are the settings of the derived node.
  PhRhythmNode(const std::string &name, const std::string &every,
               std::initializer_list<float> own = {});
};

// The processor of one: says when, and ends what was begun.
class PhRhythmProcessor : public PhAudioProcessor {
private:
  PhAudioGrid _grid;
  PhAudioEventQueue _ends;
  int _sampleRate = 48000;
  PhAudioTransport _transport;
  double _step = 1.0;
  float _gate = 1.0f;
  int _frames = 0;

public:
  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void takeOver(PhAudioProcessor &previous) override;

protected:
  // A step begins.
  virtual void onStep(const PhAudioProcessBlock &block, int64_t line,
                      int offset, PhAudioEventList &out) = 0;
  // Before the steps of a block. `breaks`: the music has stopped, or is
  // somewhere else.
  virtual void onBlock(const PhAudioProcessBlock &block, bool breaks) {
    (void)block;
    (void)breaks;
  }

  // Plays a note, `steps` long.
  void play(int offset, int number, float velocity, PhAudioEventList &out,
            double steps = 1.0);
  const PhAudioTransport &transport() const { return _transport; }
  double step() const { return _step; } // in quarters
};
