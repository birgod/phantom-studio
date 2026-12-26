#include "graph/nodes/signal/PhSignalSpreadNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <numbers>
#include <utility>

namespace {

class SpreadProcessor : public PhAudioProcessor {
private:
  // A channel's value is `base` + `amount` * `add` + `base` * `amount` * `of`.
  struct Place {
    float add = 0.0f;
    float of = 0.0f;
  };
  std::vector<Place> _places;
  PhAudioGlide _value;
  PhAudioGlide _amount;

public:
  SpreadProcessor(PhSignalSpreadPattern pattern, int channels, int seed) {
    // splitmix64: a seed next to another is nothing like it.
    uint64_t state = static_cast<uint64_t>(seed) * 0x9e3779b97f4a7c15ull;
    for (int c = 0; c < channels; ++c) {
      Place place;
      const auto at = static_cast<float>(c);
      switch (pattern) {
      case PhSignalSpreadPattern::Same:
        break;
      case PhSignalSpreadPattern::Steps:
        place.add = at;
        break;
      case PhSignalSpreadPattern::Even:
        place.add =
            channels > 1 ? at / static_cast<float>(channels - 1) - 0.5f : 0.0f;
        break;
      case PhSignalSpreadPattern::Random: {
        state += 0x9e3779b97f4a7c15ull;
        uint64_t mixed = state;
        mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ull;
        mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebull;
        mixed ^= mixed >> 31;
        place.add = static_cast<float>(
            static_cast<double>(mixed >> 11) * 0x1p-52 - 1.0);
        break;
      }
      case PhSignalSpreadPattern::Harmonics:
        place.of = at;
        break;
      }
      _places.push_back(place);
    }
  }

  void prepare(const PhAudioProcessSetup &setup) override {
    _value.prepare(0.005, std::max(1, setup.sampleRate));
    _amount.prepare(0.005, std::max(1, setup.sampleRate));
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<SpreadProcessor *>(&previous)) {
      _value.takeOver(from->_value);
      _amount.takeOver(from->_amount);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    _value.setTarget(phParameter(block, 0));
    _amount.setTarget(phParameter(block, 1));
    const int channels =
        std::min(block.outputChannels, static_cast<int>(_places.size()));
    for (int f = 0; f < block.frames; ++f) {
      const auto value = static_cast<float>(_value.next());
      const auto amount = static_cast<float>(_amount.next());
      for (int c = 0; c < channels; ++c) {
        const float *more = phPinChannel(block, in, c);
        const float base = value + (more ? more[f] : 0.0f);
        const Place &place = _places[static_cast<size_t>(c)];
        block.output[c][f] =
            base + amount * place.add + base * amount * place.of;
      }
    }
  }
};

class MixdownProcessor : public PhAudioProcessor {
private:
  PhAudioGlide _width;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _width.prepare(0.005, std::max(1, setup.sampleRate));
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<MixdownProcessor *>(&previous))
      _width.takeOver(from->_width);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const int outputs = block.outputChannels;
    for (int c = 0; c < outputs; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
    if (in.channels < 1 || outputs < 1)
      return;

    // The width moves over the block in a straight line, so that where each
    // channel is has to be worked out only twice.
    _width.setTarget(phParameter(block, 0));
    const double from = _width.value();
    double to = from;
    for (int f = 0; f < block.frames; ++f)
      to = _width.next();
    const double level = 1.0 / std::sqrt(in.channels);
    for (int i = 0; i < in.channels; ++i) {
      const double side =
          in.channels > 1 ? 2.0 * i / (in.channels - 1) - 1.0 : 0.0;
      for (int c = 0; c < outputs; ++c) {
        const double first = level * share(side * from, c, outputs);
        const double last = level * share(side * to, c, outputs);
        if (first == 0.0 && last == 0.0)
          continue;
        const float *source = block.input[in.first + i];
        const double step = (last - first) / block.frames;
        for (int f = 0; f < block.frames; ++f)
          block.output[c][f] +=
              source[f] * static_cast<float>(first + step * (f + 1));
      }
    }
  }

private:
  // How much of a sound at `side`, -1 to 1 over all of the outputs, is heard on
  // one of them: the two next to it share it, as loud wherever it is.
  static double share(double side, int output, int outputs) {
    const double at = (side + 1.0) / 2.0 * (outputs - 1);
    const double away = std::abs(at - output);
    return away < 1.0 ? std::cos(away * std::numbers::pi / 2.0) : 0.0;
  }
};

class ChooseProcessor : public PhAudioProcessor {
private:
  std::vector<int> _chosen;

public:
  explicit ChooseProcessor(std::vector<int> chosen)
      : _chosen(std::move(chosen)) {}

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    for (int c = 0; c < block.outputChannels; ++c) {
      const int from = c < static_cast<int>(_chosen.size())
                           ? _chosen[static_cast<size_t>(c)] - 1
                           : -1;
      if (from >= 0 && from < in.channels)
        std::copy_n(block.input[in.first + from], block.frames,
                    block.output[c]);
      else
        std::fill_n(block.output[c], block.frames, 0.0f);
    }
  }
};

} // namespace

PhSignalSpreadNode::PhSignalSpreadNode()
    : PhSignalSettingsNode("Channel Spread", {0.0f, 1.0f}) {
  addSignalInput("in");
  addSignalOutput("out");
}

void PhSignalSpreadNode::setChannels(int channels) {
  channels = std::clamp(channels, 1, kMostChannels);
  if (_channels == channels)
    return;
  _channels = channels;
  notifyPropertyChanged("channels");
}

void PhSignalSpreadNode::setPattern(PhSignalSpreadPattern pattern) {
  if (_pattern == pattern)
    return;
  _pattern = pattern;
  notifyPropertyChanged("pattern");
}

void PhSignalSpreadNode::setSeed(int seed) {
  if (_seed == seed)
    return;
  _seed = seed;
  notifyPropertyChanged("seed");
}

std::unique_ptr<PhAudioProcessor>
PhSignalSpreadNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<SpreadProcessor>(_pattern, _channels, _seed);
}

int PhSignalSpreadNode::outputChannels(int, int) const { return _channels; }

uint64_t PhSignalSpreadNode::processorSignature() const {
  return (static_cast<uint64_t>(static_cast<uint32_t>(_seed)) << 16) +
         (static_cast<uint64_t>(_pattern) << 8) +
         static_cast<uint64_t>(_channels);
}

PhSignalMixdownNode::PhSignalMixdownNode()
    : PhSignalSettingsNode("Channel Mixdown", {1.0f}) {
  addSignalInput("in");
  addSignalOutput("out");
}

void PhSignalMixdownNode::setChannels(int channels) {
  channels = std::clamp(channels, 0, 64);
  if (_channels == channels)
    return;
  _channels = channels;
  notifyPropertyChanged("channels");
}

std::unique_ptr<PhAudioProcessor>
PhSignalMixdownNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<MixdownProcessor>();
}

uint64_t PhSignalMixdownNode::processorSignature() const {
  return static_cast<uint64_t>(_channels);
}

int PhSignalMixdownNode::outputChannels(int, int deviceChannels) const {
  return _channels > 0 ? _channels : deviceChannels;
}

PhSignalChooseNode::PhSignalChooseNode() : PhSignalGraphNode("Channel Choose") {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("in");
  addSignalOutput("out");
}

void PhSignalChooseNode::setChannels(const std::string &channels) {
  if (_channels == channels)
    return;
  _channels = channels;
  notifyPropertyChanged("channels");
}

std::vector<int> PhSignalChooseNode::chosen() const {
  std::vector<int> chosen;
  int number = -1;
  int from = -1;      // of a range whose end is being read
  bool apart = false; // whether a space came after the number
  const auto take = [&] {
    if (number < 0)
      return;
    const int first = from >= 0 ? from : number;
    const int step = number < first ? -1 : 1;
    for (int c = first; chosen.size() < kMostChannels; c += step) {
      chosen.push_back(c);
      if (c == number)
        break;
    }
    number = -1;
    from = -1;
  };
  for (const char c : _channels) {
    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
      if (apart)
        take();
      apart = false;
      number = std::min(1000, std::max(0, number) * 10 + (c - '0'));
    } else if (c == '-' && number >= 0 && from < 0) {
      from = number;
      number = -1;
      apart = false;
    } else if (c == ' ') {
      apart = number >= 0;
    } else {
      take();
      from = -1;
      apart = false;
    }
  }
  take();
  return chosen;
}

std::unique_ptr<PhAudioProcessor>
PhSignalChooseNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ChooseProcessor>(chosen());
}

int PhSignalChooseNode::outputChannels(int, int) const {
  return std::max(1, static_cast<int>(chosen().size()));
}

uint64_t PhSignalChooseNode::processorSignature() const {
  return std::hash<std::string>{}(_channels);
}

PH_REGISTRATION {
  PhEnum<PhSignalSpreadPattern>("SignalSpreadPattern")
      .module("Graph")
      .value("Same", PhSignalSpreadPattern::Same)
      .value("Steps", PhSignalSpreadPattern::Steps)
      .value("Even", PhSignalSpreadPattern::Even)
      .value("Random", PhSignalSpreadPattern::Random)
      .value("Harmonics", PhSignalSpreadPattern::Harmonics);

  PhType<PhSignalSpreadNode>("SignalSpreadNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A value for each of many channels, laid out around one. Wired "
                "to an Oscillator's fm it is as many oscillators, to a State "
                "Variable Filter's modulation as many filters. What comes in "
                "is added to the value.")
      .property("channels", &PhSignalSpreadNode::channels,
                &PhSignalSpreadNode::setChannels)
      .meta(PhMeta::Description, "How many there are.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, PhSignalSpreadNode::kMostChannels)
      .property("pattern", &PhSignalSpreadNode::pattern,
                &PhSignalSpreadNode::setPattern)
      .meta(PhMeta::Description,
            "Steps adds the amount from each to the next; Even lays them over "
            "a range that wide around the value; Random puts each no further "
            "away than that; Harmonics makes them the value times 1, 2, 3 "
            "when the amount is 1.")
      .property("value", &PhSignalSpreadNode::value,
                &PhSignalSpreadNode::setValue)
      .meta(PhMeta::Description, "What they are laid out around.")
      .property("amount", &PhSignalSpreadNode::amount,
                &PhSignalSpreadNode::setAmount)
      .meta(PhMeta::Description, "How much they differ.")
      .property("seed", &PhSignalSpreadNode::seed, &PhSignalSpreadNode::setSeed)
      .meta(PhMeta::Description, "Another number is another chance.")
      .meta(PhMeta::EditorVisibleWhen, "pattern")
      .meta(PhMeta::EditorVisibleEquals, PhSignalSpreadPattern::Random);

  PhType<PhSignalMixdownNode>("SignalMixdownNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Many channels laid out over a few, from the first to the "
                "last, and no louder for being many.")
      .property("channels", &PhSignalMixdownNode::channels,
                &PhSignalMixdownNode::setChannels)
      .meta(PhMeta::Description, "How many are left; 0 is what the bus has.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 64)
      .property("width", &PhSignalMixdownNode::width,
                &PhSignalMixdownNode::setWidth)
      .meta(PhMeta::Description,
            "How far out they are laid; 0 puts all of them in the middle.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhSignalChooseNode>("SignalChooseNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Channels of a signal, in the order they are asked for.")
      .property("channels", &PhSignalChooseNode::channels,
                &PhSignalChooseNode::setChannels)
      .meta(PhMeta::Description,
            "Which ones, counted from 1: 2 1 swaps two, 1 3 5-8 picks some, "
            "and 0 is silence.");
}
