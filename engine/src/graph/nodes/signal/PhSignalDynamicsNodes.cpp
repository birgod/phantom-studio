#include "graph/nodes/signal/PhSignalDynamicsNodes.hpp"

#include "audio/dsp/PhAudioDynamics.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

namespace {

// The loudest of a pin's channels: they are turned down together, or the sound
// would move from side to side.
float loudest(const PhAudioProcessBlock &block, const PhAudioPort &pin,
              int frame) {
  float peak = 0.0f;
  for (int c = 0; c < pin.channels; ++c)
    peak = std::max(peak, std::abs(block.input[pin.first + c][frame]));
  return peak;
}

void scale(const PhAudioProcessBlock &block, int frame, float gain) {
  const PhAudioPort in = block.inputPort(0);
  for (int c = 0; c < block.outputChannels; ++c) {
    const float *input = phPinChannel(block, in, c);
    block.output[c][frame] = input ? input[frame] * gain : 0.0f;
  }
}

class CompressorProcessor : public PhAudioProcessor {
private:
  PhAudioReduction _reduction;
  PhAudioGlide _makeup;
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _reduction = {};
    _makeup.prepare(0.005, _sampleRate);
  }
  void reset() override { _reduction = {}; }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<CompressorProcessor *>(&previous)) {
      _reduction = from->_reduction;
      _makeup.takeOver(from->_makeup);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort key = block.inputPort(1);
    const PhAudioPort followed = key.connected ? key : block.inputPort(0);
    const PhAudioReduction::Settings settings{
        .threshold = phParameter(block, 0),
        .ratio = phParameter(block, 1),
        .knee = phParameter(block, 2),
        .attack = phApproach(phParameter(block, 3), _sampleRate),
        .release = phApproach(phParameter(block, 4), _sampleRate),
    };
    _makeup.setTarget(phParameter(block, 5));

    for (int f = 0; f < block.frames; ++f) {
      const double reduction = _reduction.next(
          phGainToDecibels(loudest(block, followed, f)), settings);
      scale(block, f,
            phDecibelsToGain(static_cast<float>(reduction + _makeup.next())));
    }
  }
};

// How long the limiter looks at a sound before it gives it.
int framesAhead(int sampleRate) {
  return std::max(1, static_cast<int>(0.005 * std::max(1, sampleRate)));
}

class LimiterProcessor : public PhAudioProcessor {
private:
  struct State {
    std::vector<float> held; // the sound, one channel after the other
    std::vector<float> gains;
    // The lowest of the last gains, found without looking at all of them: a
    // queue in which nothing is behind something lower.
    std::vector<float> lowest;
    std::vector<int64_t> since;
    size_t first = 0;
    size_t count = 0;
    int64_t frame = 0;
    double sum = 0.0;
    double gain = 1.0;
  };
  State _state;
  int _ahead = 1;
  int _channels = 0;
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _channels = std::max(0, setup.outputChannels);
    _ahead = framesAhead(_sampleRate);
    reset();
  }

  void reset() override {
    const auto ahead = static_cast<size_t>(_ahead);
    // Only the first of these allocates, in prepare().
    _state.held.assign(ahead * _channels, 0.0f);
    _state.gains.assign(ahead, 1.0f);
    _state.lowest.assign(ahead, 1.0f);
    _state.since.assign(ahead, 0);
    _state.first = 0;
    _state.count = 0;
    _state.frame = 0;
    _state.sum = _ahead;
    _state.gain = 1.0;
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<LimiterProcessor *>(&previous);
        from && from->_ahead == _ahead && from->_channels == _channels)
      std::swap(_state, from->_state);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const float ceiling = phDecibelsToGain(phParameter(block, 0));
    const double release = phApproach(phParameter(block, 1), _sampleRate);
    const int channels = std::min(_channels, block.outputChannels);
    const auto ahead = static_cast<size_t>(_ahead);
    State &s = _state;

    for (int f = 0; f < block.frames; ++f, ++s.frame) {
      const float peak = loudest(block, in, f);
      // Not a number counts as no sound; it is not let through either.
      const float wanted = peak > ceiling ? ceiling / peak : 1.0f;

      if (s.count > 0 && s.since[s.first] <= s.frame - _ahead) {
        s.first = (s.first + 1) % ahead;
        --s.count;
      }
      while (s.count > 0 && s.lowest[(s.first + s.count - 1) % ahead] >= wanted)
        --s.count;
      const size_t last = (s.first + s.count) % ahead;
      s.lowest[last] = wanted;
      s.since[last] = s.frame;
      ++s.count;

      // Down at once, back slowly, and then evened out over the time it looks
      // ahead: each of the gains that make the mean is low enough for the
      // sample they meet at.
      const double low = s.lowest[s.first];
      s.gain = std::min(low, s.gain + (1.0 - s.gain) * release);
      const auto at = static_cast<size_t>(s.frame % _ahead);
      s.sum += s.gain - s.gains[at];
      s.gains[at] = static_cast<float>(s.gain);
      if (at == 0) { // what rounding left behind
        s.sum = 0.0;
        for (const float gain : s.gains)
          s.sum += gain;
      }
      const auto gain = static_cast<float>(s.sum / _ahead);

      const auto out = static_cast<size_t>((s.frame + 1) % _ahead);
      for (int c = 0; c < channels; ++c) {
        float *held = s.held.data() + static_cast<size_t>(c) * ahead;
        const float *input = phPinChannel(block, in, c);
        const float x = input ? input[f] : 0.0f;
        held[at] = std::isfinite(x) ? x : 0.0f;
        block.output[c][f] = std::clamp(held[out] * gain, -ceiling, ceiling);
      }
    }
  }
};

class NoiseGateProcessor : public PhAudioProcessor {
private:
  bool _open = false;
  int _left = 0; // frames it stays open for
  double _gain = 0.0;
  bool _started = false;
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    reset();
  }
  void reset() override {
    _open = false;
    _left = 0;
    _started = false;
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<NoiseGateProcessor *>(&previous)) {
      _open = from->_open;
      _left = from->_left;
      _gain = from->_gain;
      _started = from->_started;
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort key = block.inputPort(1);
    const PhAudioPort followed = key.connected ? key : block.inputPort(0);
    const float opens = phDecibelsToGain(phParameter(block, 0));
    const float shuts =
        phDecibelsToGain(phParameter(block, 0) - phParameter(block, 1));
    const double floor = phDecibelsToGain(phParameter(block, 2));
    const double attack = phApproach(phParameter(block, 3), _sampleRate);
    const int hold = static_cast<int>(phParameter(block, 4) * _sampleRate);
    const double release = phApproach(phParameter(block, 5), _sampleRate);
    if (!_started) {
      _gain = floor;
      _started = true;
    }

    for (int f = 0; f < block.frames; ++f) {
      const float level = loudest(block, followed, f);
      if (level > opens || (_open && level > shuts)) {
        _open = true;
        _left = hold;
      } else if (_left > 0) {
        --_left;
      } else {
        _open = false;
      }
      const double wanted = _open ? 1.0 : floor;
      _gain += (wanted - _gain) * (_open ? attack : release);
      scale(block, f, static_cast<float>(_gain));
    }
  }
};

class NormalizeProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const std::atomic<uint32_t>> _resets;
  uint32_t _seen;
  double _heard = 0.0; // the loudest so far
  double _gain = 1.0;
  int _sampleRate = 48000;

public:
  explicit NormalizeProcessor(
      std::shared_ptr<const std::atomic<uint32_t>> resets)
      : _resets(std::move(resets)), _seen(_resets->load()) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void reset() override {
    _heard = 0.0;
    _gain = 1.0;
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<NormalizeProcessor *>(&previous)) {
      _seen = from->_seen;
      _heard = from->_heard;
      _gain = from->_gain;
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    if (const uint32_t now = _resets->load(std::memory_order_acquire);
        now != _seen) {
      _seen = now;
      _heard = 0.0;
    }
    const PhAudioPort in = block.inputPort(0);
    const double level = phDecibelsToGain(phParameter(block, 0));
    const double most = phDecibelsToGain(phParameter(block, 1));
    const double release = phParameter(block, 2);
    const double forget =
        release > 0.0 ? phApproach(release, _sampleRate) : 0.0;
    const double up = phApproach(0.05, _sampleRate);
    for (int f = 0; f < block.frames; ++f) {
      const double peak = loudest(block, in, f);
      if (std::isfinite(peak))
        _heard = std::max(peak, _heard - _heard * forget);
      // Before there was anything it is as it is.
      const double wanted =
          _heard > 1e-9 ? std::min(level / _heard, most) : 1.0;
      // Down at once, or it would be louder than was wanted.
      _gain = wanted < _gain ? wanted : _gain + (wanted - _gain) * up;
      scale(block, f, static_cast<float>(_gain));
    }
  }
};

} // namespace

PhSignalCompressorNode::PhSignalCompressorNode()
    : PhSignalSettingsNode("Compressor",
                           {-18.0f, 4.0f, 6.0f, 0.01f, 0.15f, 0.0f}) {
  addSignalInput("in");
  addSignalInput("key");
  addSignalOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhSignalCompressorNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<CompressorProcessor>();
}

PhSignalLimiterNode::PhSignalLimiterNode()
    : PhSignalSettingsNode("Limiter", {-1.0f, 0.1f}) {
  addSignalInput("in");
  addSignalOutput("out");
}

int PhSignalLimiterNode::latency(const PhAudioProcessSetup &setup) const {
  return framesAhead(setup.sampleRate) - 1; // the one it is at among them
}

std::unique_ptr<PhAudioProcessor>
PhSignalLimiterNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<LimiterProcessor>();
}

PhSignalNoiseGateNode::PhSignalNoiseGateNode()
    : PhSignalSettingsNode("Noise Gate",
                           {-40.0f, 6.0f, -80.0f, 0.002f, 0.05f, 0.1f}) {
  addSignalInput("in");
  addSignalInput("key");
  addSignalOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhSignalNoiseGateNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<NoiseGateProcessor>();
}

struct PhSignalNormalizeNode::Impl {
  std::shared_ptr<std::atomic<uint32_t>> resets =
      std::make_shared<std::atomic<uint32_t>>(0);
};

PhSignalNormalizeNode::PhSignalNormalizeNode()
    : PhSignalSettingsNode("Normalize", {-1.0f, 40.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("reset");
  addSignalInput("in");
  addSignalOutput("out");
}
PhSignalNormalizeNode::~PhSignalNormalizeNode() = default;

void PhSignalNormalizeNode::process() {
  _impl->resets->fetch_add(1, std::memory_order_release);
}

std::unique_ptr<PhAudioProcessor>
PhSignalNormalizeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<NormalizeProcessor>(_impl->resets);
}

PH_REGISTRATION {
  PhType<PhSignalCompressorNode>("SignalCompressorNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Turns down what is louder than the threshold, so that loud "
                "and quiet are nearer to each other. What is wired to key "
                "is listened to in place of the sound itself.")
      .property("threshold", &PhSignalCompressorNode::threshold,
                &PhSignalCompressorNode::setThreshold)
      .meta(PhMeta::Description, "From how loud on it is turned down.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -80.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Step, 0.5)
      .property("ratio", &PhSignalCompressorNode::ratio,
                &PhSignalCompressorNode::setRatio)
      .meta(PhMeta::Description,
            "How many decibels past the threshold are left as one.")
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 100.0)
      .meta(PhMeta::Step, 0.5)
      .property("knee", &PhSignalCompressorNode::knee,
                &PhSignalCompressorNode::setKnee)
      .meta(PhMeta::Description,
            "Over how wide a range around the threshold it sets in.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 40.0)
      .meta(PhMeta::Step, 1.0)
      .property("attack", &PhSignalCompressorNode::attack,
                &PhSignalCompressorNode::setAttack)
      .meta(PhMeta::Description, "How long it takes to turn down.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.001)
      .property("release", &PhSignalCompressorNode::release,
                &PhSignalCompressorNode::setRelease)
      .meta(PhMeta::Description, "How long it takes to come back.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Step, 0.01)
      .property("makeup", &PhSignalCompressorNode::makeup,
                &PhSignalCompressorNode::setMakeup)
      .meta(PhMeta::Description, "How much all of it is raised afterwards.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -24.0)
      .meta(PhMeta::Max, 48.0)
      .meta(PhMeta::Step, 0.5);

  PhType<PhSignalLimiterNode>("SignalLimiterNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Lets nothing past the ceiling. It looks 5 ms ahead to be "
                "down in time, and so is that much late.")
      .property("ceiling", &PhSignalLimiterNode::ceiling,
                &PhSignalLimiterNode::setCeiling)
      .meta(PhMeta::Description, "How loud it can get at the most.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Step, 0.1)
      .property("release", &PhSignalLimiterNode::release,
                &PhSignalLimiterNode::setRelease)
      .meta(PhMeta::Description, "How long it takes to come back.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhSignalNoiseGateNode>("SignalNoiseGateNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Shuts out what is quieter than the threshold. What is "
                "wired to key is listened to in place of the sound itself.")
      .property("threshold", &PhSignalNoiseGateNode::threshold,
                &PhSignalNoiseGateNode::setThreshold)
      .meta(PhMeta::Description, "How loud it has to be to open.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -100.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Step, 0.5)
      .property("hysteresis", &PhSignalNoiseGateNode::hysteresis,
                &PhSignalNoiseGateNode::setHysteresis)
      .meta(PhMeta::Description,
            "How far below the threshold it has to fall to shut again, so "
            "that it does not flutter.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 40.0)
      .meta(PhMeta::Step, 0.5)
      .property("range", &PhSignalNoiseGateNode::range,
                &PhSignalNoiseGateNode::setRange)
      .meta(PhMeta::Description, "How far down what is shut out is turned.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -120.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Step, 1.0)
      .property("attack", &PhSignalNoiseGateNode::attack,
                &PhSignalNoiseGateNode::setAttack)
      .meta(PhMeta::Description, "How long it takes to open.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.001)
      .property("hold", &PhSignalNoiseGateNode::hold,
                &PhSignalNoiseGateNode::setHold)
      .meta(PhMeta::Description, "How long it stays open at the least.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Step, 0.01)
      .property("release", &PhSignalNoiseGateNode::release,
                &PhSignalNoiseGateNode::setRelease)
      .meta(PhMeta::Description, "How long it takes to shut.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 5.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhSignalNormalizeNode>("SignalNormalizeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Normalize")
      .typeMeta(PhMeta::Description,
                "Turns a sound up or down by the loudest it has been so far, "
                "to be as loud as is wanted and never louder. A pulse at reset "
                "has it listen anew.")
      .property("level", &PhSignalNormalizeNode::level,
                &PhSignalNormalizeNode::setLevel)
      .meta(PhMeta::Description, "How loud its loudest part is to be.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, -60.0)
      .meta(PhMeta::Max, 0.0)
      .meta(PhMeta::Step, 0.1)
      .property("most", &PhSignalNormalizeNode::most,
                &PhSignalNormalizeNode::setMost)
      .meta(PhMeta::Description,
            "How far up it turns what is quiet, at the most.")
      .meta(PhMeta::Unit, "dB")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 80.0)
      .meta(PhMeta::Step, 1.0)
      .property("release", &PhSignalNormalizeNode::release,
                &PhSignalNormalizeNode::setRelease)
      .meta(PhMeta::Description,
            "How long it takes to forget how loud it was. 0 never does.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 600.0)
      .meta(PhMeta::Step, 0.1);
}
