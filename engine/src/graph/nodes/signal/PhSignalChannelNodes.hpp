#pragma once

#include "graph/PhSignalPinRow.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

// What takes channels apart, puts them together, and chooses between signals.

// Each channel of a signal at an output of its own.
class PH_API PhSignalSplitNode : public PhSignalGraphNode {
private:
  PhSignalPinRow _pins;

public:
  static constexpr int kMostPins = 64;

  PhSignalSplitNode();

  int channels() const { return _pins.count(); }
  void setChannels(int channels);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputChannels(int inputChannels, int deviceChannels) const override;
  uint64_t processorSignature() const override;
};

// The channels of everything that comes in, side by side, in the order of the
// inputs: two mono signals become a stereo one.
class PH_API PhSignalMergeNode : public PhSignalGraphNode {
private:
  PhSignalPinRow _pins;

public:
  static constexpr int kMostPins = 64;

  PhSignalMergeNode();

  int sources() const { return _pins.count(); }
  void setSources(int count);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};

// One of several signals, or something between two of them. Moving from one to
// another never clicks, so it is a switch as much as a fader.
class PH_API PhSignalCrossfadeNode : public PhSignalSettingsNode {
private:
  PhSignalPinRow _pins;
  bool _equalPower = true;

public:
  static constexpr int kMostPins = 32;

  PhSignalCrossfadeNode();

  int sources() const { return _pins.count(); }
  void setSources(int count);
  // 1 is the first input, 2 the second, and 1.5 half of each.
  float blend() const { return setting(0); }
  void setBlend(float blend) {
    setSetting(0, blend, 1.0f, static_cast<float>(kMostPins), "blend");
  }
  bool equalPower() const { return _equalPower; }
  void setEqualPower(bool equalPower);

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};
