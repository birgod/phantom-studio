#pragma once

#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Many of a thing without drawing it many times: a wire has as many channels as
// it is given, and what a wide one modulates is made that many times over.

// How the values of the channels differ.
enum class PhSignalSpreadPattern {
  Same,
  Steps,     // each `amount` more than the one before
  Even,      // evenly over a range `amount` wide, the value in the middle
  Random,    // no more than `amount` away, always the same for one `seed`
  Harmonics, // the first is the value, the next `amount` of it more, and on
};

// A value for each of many channels, laid out around one: the frequencies of a
// bank of oscillators, the places of a crowd. What comes in is added to that
// one.
class PH_API PhSignalSpreadNode : public PhSignalSettingsNode {
private:
  int _channels = 4;
  int _seed = 1;
  PhSignalSpreadPattern _pattern = PhSignalSpreadPattern::Even;

public:
  static constexpr int kMostChannels = 64;

  PhSignalSpreadNode();

  int channels() const { return _channels; }
  void setChannels(int channels);
  PhSignalSpreadPattern pattern() const { return _pattern; }
  void setPattern(PhSignalSpreadPattern pattern);
  float value() const { return setting(0); }
  void setValue(float value) { setSetting(0, value, -1e6f, 1e6f, "value"); }
  float amount() const { return setting(1); }
  void setAmount(float amount) { setSetting(1, amount, -1e6f, 1e6f, "amount"); }
  int seed() const { return _seed; }
  void setSeed(int seed);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
  uint64_t processorSignature() const override;
};

// Many channels laid out over a few, from the first to the last. As loud as one
// of them would be, when they are different sounds.
class PH_API PhSignalMixdownNode : public PhSignalSettingsNode {
private:
  int _channels = 2;

public:
  PhSignalMixdownNode();

  // 0 is as many as the bus has.
  int channels() const { return _channels; }
  void setChannels(int channels);
  // How far out they are laid: 1 is from the first to the last, 0 puts all of
  // them in the middle.
  float width() const { return setting(0); }
  void setWidth(float width) { setSetting(0, width, 0.0f, 1.0f, "width"); }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
  uint64_t processorSignature() const override;
};

// Channels of a signal, in the order they are asked for: `2 1` swaps two,
// `1 3 5-8` picks some of them, `1 1` doubles one, and 0 is silence.
class PH_API PhSignalChooseNode : public PhSignalGraphNode {
private:
  std::string _channels = "1";

  std::vector<int> chosen() const;

public:
  static constexpr size_t kMostChannels = 64;

  PhSignalChooseNode();

  const std::string &channels() const { return _channels; }
  void setChannels(const std::string &channels);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
  uint64_t processorSignature() const override;
};
