#include "graph/nodes/signal/PhSignalReverbNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>
#include <vector>

namespace {

// Eight delay lines that feed each other (a feedback delay network): each one's
// end goes back into all of them through a mirror that loses nothing, so how
// fast it dies away is only what is taken off on the way round.
class ReverbProcessor : public PhAudioProcessor {
private:
  static constexpr int kLines = 8;
  static constexpr int kDiffusers = 4;
  // Seconds, at the largest. No two share a measure, or their echoes would
  // meet and be heard as a tone.
  static constexpr std::array<double, kLines> kLengths{
      0.0721, 0.0797, 0.0883, 0.0971, 0.1063, 0.1151, 0.1259, 0.1373};
  static constexpr std::array<double, kDiffusers> kDiffusion{0.0043, 0.0067,
                                                             0.0097, 0.0131};

  struct Line {
    std::vector<float> samples;
    int at = 0;

    void prepare(int frames) {
      samples.assign(static_cast<size_t>(frames) + 4, 0.0f);
      at = 0;
    }
    float read(double delay) const {
      const int length = static_cast<int>(samples.size());
      delay = std::clamp(delay, 1.0, length - 2.0);
      const int whole = static_cast<int>(delay);
      const auto part = static_cast<float>(delay - whole);
      const int newer = at >= whole ? at - whole : at - whole + length;
      const int older = newer > 0 ? newer - 1 : length - 1;
      return samples[newer] + (samples[older] - samples[newer]) * part;
    }
    void write(float value) {
      samples[at] = value;
      at = at + 1 < static_cast<int>(samples.size()) ? at + 1 : 0;
    }
  };

  struct State {
    std::array<Line, kLines> lines;
    std::array<Line, kDiffusers> diffusers;
    Line before;
    std::array<float, kLines> dull{}; // what the damping of each line holds
    PhAudioGlide scale;
    PhAudioGlide wait;
    PhAudioGlide mix;
  };
  State _state;
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    for (int i = 0; i < kLines; ++i)
      _state.lines[i].prepare(static_cast<int>(kLengths[i] * _sampleRate));
    for (int i = 0; i < kDiffusers; ++i)
      _state.diffusers[i].prepare(
          static_cast<int>(kDiffusion[i] * _sampleRate));
    _state.before.prepare(_sampleRate / 2);
    _state.dull = {};
    _state.scale.prepare(0.1, _sampleRate);
    _state.wait.prepare(0.05, _sampleRate);
    _state.mix.prepare(0.01, _sampleRate);
  }

  void reset() override {
    for (Line &line : _state.lines)
      std::ranges::fill(line.samples, 0.0f);
    for (Line &line : _state.diffusers)
      std::ranges::fill(line.samples, 0.0f);
    std::ranges::fill(_state.before.samples, 0.0f);
    _state.dull = {};
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<ReverbProcessor *>(&previous);
        from && from->_sampleRate == _sampleRate)
      std::swap(_state, from->_state);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    if (block.outputChannels < 2)
      return;
    const double decay = std::max(0.1f, phParameter(block, 0));
    _state.scale.setTarget(0.15 + 0.85 * phParameter(block, 1));
    const float damping = phParameter(block, 2) * 0.7f;
    _state.wait.setTarget(phParameter(block, 3) * _sampleRate + 1.0);
    _state.mix.setTarget(phParameter(block, 4));

    // What each line loses on its way: all of them 60 dB in `decay`.
    std::array<float, kLines> keep{};
    for (int i = 0; i < kLines; ++i)
      keep[i] = static_cast<float>(
          std::pow(10.0, -3.0 * kLengths[i] * _state.scale.value() / decay));

    const float *left = phPinChannel(block, in, 0);
    const float *right = phPinChannel(block, in, in.channels > 1 ? 1 : 0);
    for (int f = 0; f < block.frames; ++f) {
      const double scale = _state.scale.next();
      const float l = left ? left[f] : 0.0f;
      const float r = right ? right[f] : 0.0f;

      float x = _state.before.read(_state.wait.next());
      _state.before.write((l + r) * 0.5f);
      for (int i = 0; i < kDiffusers; ++i) {
        Line &line = _state.diffusers[i];
        const float later = line.read(kDiffusion[i] * _sampleRate);
        const float held = x + 0.6f * later;
        line.write(held);
        x = later - 0.6f * held;
      }

      std::array<float, kLines> ends{};
      float sum = 0.0f;
      for (int i = 0; i < kLines; ++i) {
        const float end =
            _state.lines[i].read(kLengths[i] * scale * _sampleRate);
        _state.dull[i] = end + (_state.dull[i] - end) * damping;
        ends[i] = _state.dull[i] * keep[i];
        sum += ends[i];
      }
      // A Householder mirror: each gets itself less a share of them all.
      const float share = sum * (2.0f / kLines);
      for (int i = 0; i < kLines; ++i)
        _state.lines[i].write(ends[i] - share + (i % 2 == 0 ? x : -x));

      const float wetLeft = (ends[0] - ends[2] + ends[4] - ends[6]) * 0.5f;
      const float wetRight = (ends[1] - ends[3] + ends[5] - ends[7]) * 0.5f;
      const auto mix = static_cast<float>(_state.mix.next());
      block.output[0][f] = l + (wetLeft - l) * mix;
      block.output[1][f] = r + (wetRight - r) * mix;
    }
    for (int c = 2; c < block.outputChannels; ++c)
      std::fill_n(block.output[c], block.frames, 0.0f);
  }
};

} // namespace

PhSignalReverbNode::PhSignalReverbNode()
    : PhSignalSettingsNode("Reverb", {2.0f, 0.5f, 0.5f, 0.02f, 0.3f}) {
  addSignalInput("in");
  addSignalOutput("out");
}

std::unique_ptr<PhAudioProcessor>
PhSignalReverbNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ReverbProcessor>();
}

int PhSignalReverbNode::outputChannels(int, int) const { return 2; }

PH_REGISTRATION {
  PhType<PhSignalReverbNode>("SignalReverbNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A room around the sound. Stereo, whatever comes in.")
      .property("decay", &PhSignalReverbNode::decay,
                &PhSignalReverbNode::setDecay)
      .meta(PhMeta::Description,
            "How long it takes to fall by 60 dB, which is about to silence.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.1)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.1)
      .property("size", &PhSignalReverbNode::size, &PhSignalReverbNode::setSize)
      .meta(PhMeta::Description,
            "How large the room is: the spacing of its echoes.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("damping", &PhSignalReverbNode::damping,
                &PhSignalReverbNode::setDamping)
      .meta(PhMeta::Description,
            "How much sooner the high frequencies are gone, as with "
            "curtains.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("preDelay", &PhSignalReverbNode::preDelay,
                &PhSignalReverbNode::setPreDelay)
      .meta(PhMeta::Description, "How long before the room answers.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.5)
      .meta(PhMeta::Step, 0.005)
      .property("mix", &PhSignalReverbNode::mix, &PhSignalReverbNode::setMix)
      .meta(PhMeta::Description,
            "How much of what is heard is the room: 0 is only the sound "
            "itself, and 1 only the room.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01);
}
