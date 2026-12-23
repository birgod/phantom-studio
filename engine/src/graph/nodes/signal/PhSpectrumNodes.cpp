#include "graph/nodes/signal/PhSpectrumNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace {

constexpr float kRound = 2.0f * std::numbers::pi_v<float>;

// How many sounds a spectrum so wide is of.
int soundsIn(int channels) { return std::max(1, (channels + 1) / 2); }

class SilentProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    for (int c = 0; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

class SplitProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort magnitude = block.outputPort(0);
    const PhAudioPort phase = block.outputPort(1);
    for (int c = 0; c < magnitude.channels; ++c) {
      const bool isThere = c * 2 < in.channels;
      const float *real = isThere ? block.input[in.first + c * 2] : nullptr;
      const float *imaginary =
          c * 2 + 1 < in.channels ? block.input[in.first + c * 2 + 1] : nullptr;
      float *loud = block.output[magnitude.first + c];
      float *round = block.output[phase.first + c];
      for (int f = 0; f < block.frames; ++f) {
        const float x = real ? real[f] : 0.0f;
        const float y = imaginary ? imaginary[f] : 0.0f;
        loud[f] = std::sqrt(x * x + y * y);
        round[f] = std::atan2(y, x);
      }
    }
  }
};

class JoinProcessor : public PhAudioProcessor {
public:
  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort magnitude = block.inputPort(0);
    const PhAudioPort phase = block.inputPort(1);
    for (int c = 0; c + 1 < block.outputChannels; c += 2) {
      const float *loud = phPinChannel(block, magnitude, c / 2);
      const float *round = phPinChannel(block, phase, c / 2);
      for (int f = 0; f < block.frames; ++f) {
        const float r = loud ? loud[f] : 0.0f;
        const float at = round ? round[f] : 0.0f;
        block.output[c][f] = r * std::cos(at);
        block.output[c + 1][f] = r * std::sin(at);
      }
    }
  }
};

class BinsProcessor : public PhAudioProcessor {
private:
  double _apart; // Hz

public:
  explicit BinsProcessor(const PhAudioProcessSetup &setup)
      : _apart(static_cast<double>(setup.sampleRate) / setup.spectrumSize) {}

  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels < 2)
      return;
    const float last = static_cast<float>(std::max(1, block.frames - 1));
    for (int f = 0; f < block.frames; ++f) {
      block.output[0][f] = static_cast<float>(f * _apart);
      block.output[1][f] = static_cast<float>(f) / last;
    }
  }
};

// Seconds, once a hop.
double pullOf(double seconds, const PhAudioProcessSetup &setup) {
  return phApproach(seconds * setup.sampleRate / setup.spectrumHop, 1);
}

class SmoothProcessor : public PhAudioProcessor {
private:
  PhAudioProcessSetup _setup;
  std::vector<std::vector<float>> _held; // by channel

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _setup = setup;
    _held.assign(static_cast<size_t>(std::max(0, setup.outputChannels)),
                 std::vector<float>(static_cast<size_t>(setup.blockSize)));
  }
  void reset() override {
    for (auto &channel : _held)
      std::ranges::fill(channel, 0.0f);
  }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<SmoothProcessor *>(&previous);
    if (from && from->_held.size() == _held.size() &&
        from->_setup.blockSize == _setup.blockSize)
      _held.swap(from->_held);
  }

  void process(const PhAudioProcessBlock &block) override {
    const auto rise = static_cast<float>(pullOf(phParameter(block, 0), _setup));
    const auto fall = static_cast<float>(pullOf(phParameter(block, 1), _setup));
    const int channels =
        std::min(block.outputChannels, static_cast<int>(_held.size()));
    for (int c = 0; c < channels; ++c) {
      const float *in = phPinChannel(block, block.inputPort(0), c);
      float *held = _held[static_cast<size_t>(c)].data();
      for (int f = 0; f < block.frames; ++f) {
        const float x = in && std::isfinite(in[f]) ? in[f] : 0.0f;
        held[f] +=
            (x - held[f]) * (std::abs(x) > std::abs(held[f]) ? rise : fall);
        block.output[c][f] = held[f];
      }
    }
  }
};

class FreezeProcessor : public PhAudioProcessor {
private:
  struct Bin {
    float loud = 0.0f;
    float round = 0.0f; // where it is
    float step = 0.0f;  // how far it goes in a hop
    float seen = 0.0f;  // where it was, of what came in
  };
  int _bins = 0;
  std::vector<std::vector<Bin>> _held; // by sound
  bool _frozen = false;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _bins = setup.blockSize;
    _held.assign(static_cast<size_t>(std::max(0, setup.outputChannels / 2)),
                 std::vector<Bin>(static_cast<size_t>(_bins)));
  }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<FreezeProcessor *>(&previous);
    if (!from || from->_bins != _bins || from->_held.size() != _held.size())
      return;
    _held.swap(from->_held);
    _frozen = from->_frozen;
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const float *by = phPinChannel(block, block.inputPort(1), 0);
    _frozen = phParameter(block, 0) != 0.0f || (by && by[0] > 0.5f);
    const int sounds =
        std::min(block.outputChannels / 2, static_cast<int>(_held.size()));
    for (int c = 0; c < sounds; ++c) {
      const float *real =
          c * 2 < in.channels ? block.input[in.first + c * 2] : nullptr;
      const float *imaginary =
          c * 2 + 1 < in.channels ? block.input[in.first + c * 2 + 1] : nullptr;
      std::vector<Bin> &held = _held[static_cast<size_t>(c)];
      for (int f = 0; f < std::min(block.frames, _bins); ++f) {
        Bin &bin = held[static_cast<size_t>(f)];
        const float x = real ? real[f] : 0.0f;
        const float y = imaginary ? imaginary[f] : 0.0f;
        const float round = std::atan2(y, x);
        if (_frozen) {
          // It goes on round as fast as it did, or it would be a click that
          // repeats, not a tone.
          bin.round = std::remainder(bin.round + bin.step, kRound);
          block.output[c * 2][f] = bin.loud * std::cos(bin.round);
          block.output[c * 2 + 1][f] = bin.loud * std::sin(bin.round);
        } else {
          bin.loud = std::sqrt(x * x + y * y);
          bin.step = std::remainder(round - bin.seen, kRound);
          bin.round = round;
          block.output[c * 2][f] = x;
          block.output[c * 2 + 1][f] = y;
        }
        bin.seen = round;
      }
    }
  }
};

} // namespace

PhDiagnostic PhSpectrumNode::status() const {
  return _astray.load(std::memory_order_relaxed)
             ? PhDiagnostic::error("It works on a spectrum, which there is "
                                   "only in a Spectral: put it in one.")
             : PhDiagnostic::ok("");
}

std::unique_ptr<PhAudioProcessor>
PhSpectrumNode::createProcessor(const PhAudioProcessSetup &setup) const {
  const bool astray = setup.spectrumSize <= 0 || setup.spectrumHop <= 0;
  _astray.store(astray, std::memory_order_relaxed);
  if (astray)
    return std::make_unique<SilentProcessor>();
  return createSpectral(setup);
}

PhSpectrumSplitNode::PhSpectrumSplitNode()
    : PhSpectrumNode("Spectrum Split", {}) {
  addSignalInput("in");
  addSignalOutput("magnitude");
  addSignalOutput("phase");
}
int PhSpectrumSplitNode::outputPortChannels(int, std::span<const int> inputs,
                                            int) const {
  return soundsIn(inputs.empty() ? 1 : inputs.front());
}
std::unique_ptr<PhAudioProcessor>
PhSpectrumSplitNode::createSpectral(const PhAudioProcessSetup &) const {
  return std::make_unique<SplitProcessor>();
}

PhSpectrumJoinNode::PhSpectrumJoinNode() : PhSpectrumNode("Spectrum Join", {}) {
  addSignalInput("magnitude");
  addSignalInput("phase");
  addSignalOutput("out");
}
int PhSpectrumJoinNode::outputPortChannels(int, std::span<const int> inputs,
                                           int) const {
  int widest = 1;
  for (const int channels : inputs)
    widest = std::max(widest, channels);
  return widest * 2;
}
std::unique_ptr<PhAudioProcessor>
PhSpectrumJoinNode::createSpectral(const PhAudioProcessSetup &) const {
  return std::make_unique<JoinProcessor>();
}

PhSpectrumBinsNode::PhSpectrumBinsNode() : PhSpectrumNode("Spectrum Bins", {}) {
  addSignalOutput("frequency");
  addSignalOutput("position");
}
int PhSpectrumBinsNode::outputPortChannels(int, std::span<const int>,
                                           int) const {
  return 1;
}
std::unique_ptr<PhAudioProcessor>
PhSpectrumBinsNode::createSpectral(const PhAudioProcessSetup &setup) const {
  return std::make_unique<BinsProcessor>(setup);
}

PhSpectrumSmoothNode::PhSpectrumSmoothNode()
    : PhSpectrumNode("Spectrum Smooth", {0.0f, 0.2f}) {
  addSignalInput("in");
  addSignalOutput("out");
}
std::unique_ptr<PhAudioProcessor>
PhSpectrumSmoothNode::createSpectral(const PhAudioProcessSetup &) const {
  return std::make_unique<SmoothProcessor>();
}

PhSpectrumFreezeNode::PhSpectrumFreezeNode()
    : PhSpectrumNode("Spectrum Freeze", {0.0f}) {
  addSignalInput("in");
  addSignalInput("freeze");
  addSignalOutput("out");
}
int PhSpectrumFreezeNode::outputPortChannels(int, std::span<const int> inputs,
                                             int) const {
  return soundsIn(inputs.empty() ? 1 : inputs.front()) * 2;
}
std::unique_ptr<PhAudioProcessor>
PhSpectrumFreezeNode::createSpectral(const PhAudioProcessSetup &) const {
  return std::make_unique<FreezeProcessor>();
}

PH_REGISTRATION {
  PhType<PhSpectrumSplitNode>("SpectrumSplitNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "In a Spectral: how loud each frequency is, 1 for a sine as "
                "high as 1, and its phase in radians. One channel of each for "
                "a sound.")
      .readOnlyProperty("status", &PhSpectrumSplitNode::status);

  PhType<PhSpectrumJoinNode>("SpectrumJoinNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "In a Spectral: a spectrum again of magnitudes and phases. "
                "The magnitudes of one sound and the phases of another make "
                "the second speak like the first.")
      .readOnlyProperty("status", &PhSpectrumJoinNode::status);

  PhType<PhSpectrumBinsNode>("SpectrumBinsNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "In a Spectral: which frequency each sample is, in hertz, and "
                "as a position from 0 to 1. A Signal Expression makes a filter "
                "of any shape of it: frequency > 200 && frequency < 3000.")
      .readOnlyProperty("status", &PhSpectrumBinsNode::status);

  PhType<PhSpectrumSmoothNode>("SpectrumSmoothNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "In a Spectral: each frequency by itself on its way to how "
                "loud it is now. For magnitudes, not for a whole spectrum: "
                "what goes round averages out.")
      .property("rise", &PhSpectrumSmoothNode::rise,
                &PhSpectrumSmoothNode::setRise)
      .meta(PhMeta::Description, "How long it takes to get louder.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.01)
      .property("fall", &PhSpectrumSmoothNode::fall,
                &PhSpectrumSmoothNode::setFall)
      .meta(PhMeta::Description, "How long it takes to die away.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.01)
      .readOnlyProperty("status", &PhSpectrumSmoothNode::status);

  PhType<PhSpectrumFreezeNode>("SpectrumFreezeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "In a Spectral: holds a sound as it is at one moment, and "
                "plays it on as a tone for as long as it is frozen.")
      .property("freeze", &PhSpectrumFreezeNode::freeze,
                &PhSpectrumFreezeNode::setFreeze)
      .meta(PhMeta::Description,
            "Whether it is held. A signal above 0.5 at freeze does so too.")
      .readOnlyProperty("status", &PhSpectrumFreezeNode::status);
}
