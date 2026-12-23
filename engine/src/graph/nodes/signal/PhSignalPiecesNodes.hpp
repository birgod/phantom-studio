#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>
#include <vector>

// What a signal was, kept in pieces and given back in another order.

enum class PhSignalStepOrder {
  Forward,
  Backward,
  Random,  // any of them, the same one again too
  Shuffle, // each once before any comes again
};

// Remembers what a signal is each time `write` rises above 0, the last so many
// of them, and goes on to another each time `next` does. With a signal at `at`
// it is read there instead, 0 the oldest and 1 the newest.
class PH_API PhSignalHoldStepsNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  int _seed = 0;

public:
  static constexpr int kMost = 4096;

  PhSignalHoldStepsNode();
  ~PhSignalHoldStepsNode() override;

  int size() const { return static_cast<int>(setting(0)); }
  void setSize(int count) {
    setSetting(0, static_cast<float>(count), 1.0f, kMost, "size");
  }
  PhSignalStepOrder order() const {
    return static_cast<PhSignalStepOrder>(static_cast<int>(setting(1)));
  }
  void setOrder(PhSignalStepOrder order) {
    setSetting(1, static_cast<float>(order), 0.0f, 3.0f, "order");
  }
  // Between two of them, what is at `at` is between what they are.
  bool smooth() const { return setting(2) != 0.0f; }
  void setSmooth(bool smooth) {
    setSetting(2, smooth ? 1.0f : 0.0f, 0.0f, 1.0f, "smooth");
  }
  int seed() const { return _seed; }
  void setSeed(int seed);

  // Forgets them.
  void process() override;

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};

// Cuts what is heard while a ramp lasts into pieces as long as each other, and
// plays them in another order while the next one does: a beat rearranged. So it
// is as much later as the ramp is long.
class PH_API PhSignalRearrangeNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  float _longest = 8.0f;

public:
  static constexpr int kMostPieces = 64;

  PhSignalRearrangeNode();
  ~PhSignalRearrangeNode() override;

  int pieces() const { return static_cast<int>(setting(0)); }
  void setPieces(int count) {
    setSetting(0, static_cast<float>(count), 1.0f, kMostPieces, "pieces");
  }
  // Which piece is played in each place, 1 the first; one below 0 backwards,
  // and 0 is silence. A shorter list is gone through again, and with none each
  // is in its own place.
  const std::vector<int> &order() const;
  void setOrder(const std::vector<int> &pieces);
  float fade() const { return setting(1); }
  void setFade(float seconds) { setSetting(1, seconds, 0.0f, 0.1f, "fade"); }
  // Goes on with what it has.
  bool freeze() const { return setting(2) != 0.0f; }
  void setFreeze(bool freeze) {
    setSetting(2, freeze ? 1.0f : 0.0f, 0.0f, 1.0f, "freeze");
  }
  // Room for a ramp as long as this. What comes after it is silence.
  float longest() const { return _longest; }
  void setLongest(float seconds);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;
};
