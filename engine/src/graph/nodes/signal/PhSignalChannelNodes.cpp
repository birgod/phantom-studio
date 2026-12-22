#include "graph/nodes/signal/PhSignalChannelNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <vector>

namespace {

class SplitProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    for (int c = 0; c < block.outputChannels; ++c) {
      if (const float *from = phPinChannel(block, in, c))
        std::copy_n(from, block.frames, block.output[c]);
      else
        std::fill_n(block.output[c], block.frames, 0.0f);
    }
  }
};

// The channels of the pins follow one another already.
class MergeProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c) {
      if (c < block.inputChannels)
        std::copy_n(block.input[c], block.frames, block.output[c]);
      else
        std::fill_n(block.output[c], block.frames, 0.0f);
    }
  }
};

class CrossfadeProcessor : public PhAudioProcessor {
private:
  bool _equalPower;
  std::vector<float> _gains; // of each input
  float _step = 1.0f;
  bool _started = false;

  // How much of input `index` is heard at `position`, both counted from 0.
  float share(int index, float position) const {
    const float near = 1.0f - std::abs(position - static_cast<float>(index));
    if (near <= 0.0f)
      return 0.0f;
    return _equalPower ? std::sin(near * std::numbers::pi_v<float> / 2.0f)
                       : near;
  }

public:
  CrossfadeProcessor(int inputs, bool equalPower)
      : _equalPower(equalPower), _gains(static_cast<size_t>(inputs), 0.0f) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _step = 1.0f / (0.01f * static_cast<float>(std::max(1, setup.sampleRate)));
    _started = false;
  }

  void takeOver(PhAudioProcessor &previous) override {
    const auto *from = dynamic_cast<CrossfadeProcessor *>(&previous);
    if (!from)
      return;
    std::copy_n(from->_gains.begin(),
                std::min(from->_gains.size(), _gains.size()), _gains.begin());
    _started = from->_started;
  }

  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
    const int inputs =
        std::min(static_cast<int>(_gains.size()), block.inputPortCount);
    const float position =
        std::clamp(phParameter(block, 0) - 1.0f, 0.0f,
                   static_cast<float>(std::max(0, inputs - 1)));

    for (int i = 0; i < inputs; ++i) {
      const float wanted = share(i, position);
      const float first = _started ? _gains[i] : wanted;
      if (first == 0.0f && wanted == 0.0f) {
        _gains[i] = 0.0f;
        continue;
      }
      const PhAudioPort pin = block.inputPort(i);
      float last = first;
      for (int c = 0; c < block.outputChannels; ++c) {
        const float *from = phPinChannel(block, pin, c);
        float gain = first;
        for (int f = 0; f < block.frames; ++f) {
          gain = gain < wanted ? std::min(wanted, gain + _step)
                               : std::max(wanted, gain - _step);
          if (from)
            block.output[c][f] += from[f] * gain;
        }
        last = gain;
      }
      _gains[i] = last;
    }
    _started = true;
  }
};

} // namespace

PhSignalSplitNode::PhSignalSplitNode() {
  setName("Channel Split");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  _pins.resize(*this, PhGraphPortDirection::Output, 2);
}

void PhSignalSplitNode::setChannels(int channels) {
  channels = std::clamp(channels, 1, kMostPins);
  if (_pins.count() == channels)
    return;
  _pins.resize(*this, PhGraphPortDirection::Output, channels);
  notifyPropertyChanged("channels");
}

std::unique_ptr<PhAudioProcessor>
PhSignalSplitNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<SplitProcessor>();
}

int PhSignalSplitNode::outputChannels(int, int) const { return 1; }

uint64_t PhSignalSplitNode::processorSignature() const {
  return static_cast<uint64_t>(_pins.count());
}

PhSignalMergeNode::PhSignalMergeNode() {
  setName("Channel Merge");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("out");
  _pins.resize(*this, PhGraphPortDirection::Input, 2);
}

void PhSignalMergeNode::setSources(int count) {
  count = std::clamp(count, 1, kMostPins);
  if (_pins.count() == count)
    return;
  _pins.resize(*this, PhGraphPortDirection::Input, count);
  notifyPropertyChanged("sources");
}

std::unique_ptr<PhAudioProcessor>
PhSignalMergeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<MergeProcessor>();
}

int PhSignalMergeNode::outputPortChannels(int, std::span<const int> inputs,
                                          int) const {
  return std::accumulate(inputs.begin(), inputs.end(), 0);
}

uint64_t PhSignalMergeNode::processorSignature() const {
  return static_cast<uint64_t>(_pins.count());
}

PhSignalCrossfadeNode::PhSignalCrossfadeNode()
    : PhSignalSettingsNode("Crossfade", {1.0f}) {
  addSignalOutput("out");
  _pins.resize(*this, PhGraphPortDirection::Input, 2);
}

void PhSignalCrossfadeNode::setSources(int count) {
  count = std::clamp(count, 2, kMostPins);
  if (_pins.count() == count)
    return;
  _pins.resize(*this, PhGraphPortDirection::Input, count);
  notifyPropertyChanged("sources");
}

void PhSignalCrossfadeNode::setEqualPower(bool equalPower) {
  if (_equalPower == equalPower)
    return;
  _equalPower = equalPower;
  notifyPropertyChanged("equalPower");
}

std::unique_ptr<PhAudioProcessor>
PhSignalCrossfadeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<CrossfadeProcessor>(_pins.count(), _equalPower);
}

int PhSignalCrossfadeNode::outputPortChannels(int, std::span<const int> inputs,
                                              int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
}

uint64_t PhSignalCrossfadeNode::processorSignature() const {
  return static_cast<uint64_t>(_pins.count()) * 2 + (_equalPower ? 1 : 0);
}

PH_REGISTRATION {
  PhType<PhSignalSplitNode>("SignalSplitNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Each channel of a signal at an output of its own.")
      .property("channels", &PhSignalSplitNode::channels,
                &PhSignalSplitNode::setChannels)
      .meta(PhMeta::Description, "How many outputs there are.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhSignalSplitNode::kMostPins);

  PhType<PhSignalMergeNode>("SignalMergeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "The channels of everything that comes in, side by side: two "
                "mono signals become a stereo one.")
      .property("sources", &PhSignalMergeNode::sources,
                &PhSignalMergeNode::setSources)
      .meta(PhMeta::Description, "How many inputs there are.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhSignalMergeNode::kMostPins);

  PhType<PhSignalCrossfadeNode>("SignalCrossfadeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "One of several signals, or something between two of them. "
                "Moving from one to another never clicks.")
      .property("sources", &PhSignalCrossfadeNode::sources,
                &PhSignalCrossfadeNode::setSources)
      .meta(PhMeta::Description, "How many inputs there are.")
      .meta(PhMeta::Min, 2)
      .meta(PhMeta::Max, PhSignalCrossfadeNode::kMostPins)
      .property("blend", &PhSignalCrossfadeNode::blend,
                &PhSignalCrossfadeNode::setBlend)
      .meta(PhMeta::Description,
            "Which input is heard: 1 is the first, 2 the second, and 1.5 half "
            "of each.")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, PhSignalCrossfadeNode::kMostPins)
      .meta(PhMeta::Step, 0.01)
      .property("equalPower", &PhSignalCrossfadeNode::equalPower,
                &PhSignalCrossfadeNode::setEqualPower)
      .meta(PhMeta::Description,
            "Whether two different sounds stay as loud on the way between "
            "them. Off is for two that are nearly the same.");
}
