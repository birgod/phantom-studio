#include "graph/nodes/signal/PhSignalRampNodes.hpp"

#include "audio/dsp/PhAudioChance.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioRamp.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

float numberAt(const float *channel, int frame) {
  return channel && std::isfinite(channel[frame]) ? channel[frame] : 0.0f;
}

// ── The time within one ─────────────────────────────────────────────────────

class RampTimeProcessor : public PhAudioProcessor {
private:
  std::vector<PhAudioRamp> _ramps; // of each channel
  int _sampleRate = 48000;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _ramps.assign(static_cast<size_t>(std::max(0, setup.inputChannels)),
                  PhAudioRamp(_sampleRate));
  }
  void reset() override { std::ranges::fill(_ramps, PhAudioRamp(_sampleRate)); }
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<RampTimeProcessor *>(&previous);
        from && from->_ramps.size() == _ramps.size())
      _ramps.swap(from->_ramps);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort elapsed = block.outputPort(0);
    const PhAudioPort remaining = block.outputPort(1);
    const PhAudioPort start = block.outputPort(2);
    const double second = 1.0 / _sampleRate;
    for (int c = 0; c < elapsed.channels; ++c) {
      const float *ramp = phPinChannel(block, in, c);
      if (!ramp || c >= static_cast<int>(_ramps.size())) {
        for (const PhAudioPort &out : {elapsed, remaining, start})
          std::fill_n(block.output[out.first + c], block.frames, 0.0f);
        continue;
      }
      PhAudioRamp &walk = _ramps[static_cast<size_t>(c)];
      for (int f = 0; f < block.frames; ++f) {
        const bool begins = walk.next(numberAt(ramp, f));
        block.output[elapsed.first + c][f] =
            static_cast<float>(walk.elapsed() * second);
        block.output[remaining.first + c][f] =
            static_cast<float>(walk.remaining() * second);
        block.output[start.first + c][f] = begins ? 1.0f : 0.0f;
      }
    }
  }
};

// ── Bent ────────────────────────────────────────────────────────────────────

class BendRampProcessor : public PhAudioProcessor {
private:
  PhAudioGlide _bend;
  std::vector<float> _bends; // over the block

  static double bent(double x, double bend) {
    // e to the 10th from one end to the other, at its most.
    const double steep = std::clamp(bend, -1.0, 1.0) * 10.0;
    x = std::clamp(x, 0.0, 1.0);
    return std::abs(steep) < 1e-4 ? x
                                  : std::expm1(steep * x) / std::expm1(steep);
  }

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _bend.prepare(0.01, std::max(1, setup.sampleRate));
    _bends.assign(static_cast<size_t>(std::max(1, setup.blockSize)), 0.0f);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<BendRampProcessor *>(&previous))
      _bend.takeOver(from->_bend);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort modulation = block.inputPort(1);
    _bend.setTarget(phParameter(block, 0));
    const int frames = std::min(block.frames, static_cast<int>(_bends.size()));
    for (int f = 0; f < frames; ++f)
      _bends[static_cast<size_t>(f)] = static_cast<float>(_bend.next());
    for (int c = 0; c < block.outputChannels; ++c) {
      const float *ramp = phPinChannel(block, in, c);
      const float *more =
          modulation.connected ? phPinChannel(block, modulation, c) : nullptr;
      for (int f = 0; f < frames; ++f)
        block.output[c][f] = static_cast<float>(
            bent(numberAt(ramp, f),
                 _bends[static_cast<size_t>(f)] + numberAt(more, f)));
    }
  }
};

// ── Drifting about ──────────────────────────────────────────────────────────

class ParticleProcessor : public PhAudioProcessor {
private:
  struct Particle {
    PhAudioRamp ramp;
    PhAudioChance chance;
    double at = 0.0;
    double speed = 0.0;     // in a sample
    double untilNext = 0.0; // samples to another speed
    bool lives = false;
    bool hasLived = false;
  };
  int _seed;
  int _voice = 0;
  int _sampleRate = 48000;
  std::vector<Particle> _particles; // of each channel

  void fill() {
    for (size_t i = 0; i < _particles.size(); ++i) {
      _particles[i] = {.ramp = PhAudioRamp(_sampleRate)};
      _particles[i].chance = PhAudioChance(static_cast<uint32_t>(_seed), i,
                                           static_cast<uint64_t>(_voice));
    }
  }

public:
  explicit ParticleProcessor(int seed) : _seed(seed) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _voice = setup.voice;
    _sampleRate = std::max(1, setup.sampleRate);
    _particles.resize(static_cast<size_t>(std::max(0, setup.outputChannels)));
    fill();
  }
  void reset() override { fill(); }
  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<ParticleProcessor *>(&previous);
        from && from->_seed == _seed &&
        from->_particles.size() == _particles.size())
      _particles.swap(from->_particles);
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort out = block.outputPort(0);
    const PhAudioPort alive = block.outputPort(1);
    const double low = std::min(phParameter(block, 0), phParameter(block, 1));
    const double high = std::max(phParameter(block, 0), phParameter(block, 1));
    const double start = phParameter(block, 2);
    const double startSpread = phParameter(block, 3);
    const double speed = phParameter(block, 4);
    const double speedSpread = phParameter(block, 5);
    const double interval = phParameter(block, 6) * _sampleRate;
    const auto edge = static_cast<PhSignalParticleEdge>(
        static_cast<int>(phParameter(block, 7)));

    const int channels =
        std::min(out.channels, static_cast<int>(_particles.size()));
    for (int c = 0; c < channels; ++c) {
      // With no ramp at all it lives on.
      const float *ramp = in.connected ? phPinChannel(block, in, c) : nullptr;
      Particle &p = _particles[static_cast<size_t>(c)];
      const auto drive = [&] {
        p.speed = (speed + speedSpread * p.chance.around()) / _sampleRate;
        p.untilNext = interval;
      };
      for (int f = 0; f < block.frames; ++f) {
        const bool begins = ramp ? p.ramp.next(numberAt(ramp, f)) : !p.hasLived;
        if (begins) {
          p.at = std::clamp(start + startSpread * p.chance.around(), low, high);
          p.lives = true;
          p.hasLived = true;
          drive();
        } else if (ramp && p.ramp.isResting()) {
          p.lives = false;
        } else if (p.lives) {
          if (interval > 0.0 && --p.untilNext <= 0.0)
            drive();
          p.at += p.speed;
        }
        if (p.at < low || p.at > high) {
          const double span = high - low;
          if (edge == PhSignalParticleEdge::Bounce) {
            p.at = p.at < low ? 2.0 * low - p.at : 2.0 * high - p.at;
            p.speed = -p.speed;
          } else if (edge == PhSignalParticleEdge::Wrap && span > 0.0) {
            p.at = low + std::fmod(std::fmod(p.at - low, span) + span, span);
          } else if (edge == PhSignalParticleEdge::End) {
            p.lives = false;
          }
          p.at = std::clamp(p.at, low, high);
        }
        block.output[out.first + c][f] = static_cast<float>(p.at);
        block.output[alive.first + c][f] = p.lives ? 1.0f : 0.0f;
      }
    }
  }
};

} // namespace

PhSignalRampTimeNode::PhSignalRampTimeNode() {
  setName("Ramp Time");
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalInput("ramp");
  addSignalOutput("elapsed");
  addSignalOutput("remaining");
  addSignalOutput("start");
}
std::unique_ptr<PhAudioProcessor>
PhSignalRampTimeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<RampTimeProcessor>();
}

PhSignalBendRampNode::PhSignalBendRampNode()
    : PhSignalSettingsNode("Bend Ramp", {0.5f}) {
  addSignalInput("ramp");
  addSignalInput("modulation");
  addSignalOutput("out");
}
std::unique_ptr<PhAudioProcessor>
PhSignalBendRampNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<BendRampProcessor>();
}
int PhSignalBendRampNode::outputPortChannels(int, std::span<const int> inputs,
                                             int) const {
  return inputs.empty() ? 1 : std::max(1, std::ranges::max(inputs));
}

PhSignalParticleNode::PhSignalParticleNode()
    : PhSignalSettingsNode("Particle Signal",
                           {0.0f, 1.0f, 0.5f, 0.5f, 0.0f, 1.0f, 0.25f, 0.0f}) {
  addSignalInput("ramp");
  addSignalOutput("out");
  addSignalOutput("alive");
}
void PhSignalParticleNode::setSeed(int seed) {
  if (_seed == seed)
    return;
  _seed = seed;
  notifyPropertyChanged("seed");
}
std::unique_ptr<PhAudioProcessor>
PhSignalParticleNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ParticleProcessor>(_seed);
}
int PhSignalParticleNode::outputPortChannels(int, std::span<const int> inputs,
                                             int) const {
  return inputs.empty() ? 1 : std::max(1, inputs.front());
}
uint64_t PhSignalParticleNode::processorSignature() const {
  return static_cast<uint32_t>(_seed);
}

PH_REGISTRATION {
  PhEnum<PhSignalParticleEdge>("SignalParticleEdge")
      .module("Graph")
      .value("Bounce", PhSignalParticleEdge::Bounce)
      .value("Wrap", PhSignalParticleEdge::Wrap)
      .value("Stay", PhSignalParticleEdge::Stay)
      .value("End", PhSignalParticleEdge::End);

  PhType<PhSignalRampTimeNode>("SignalRampTimeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Ramp Time")
      .typeMeta(PhMeta::Description,
                "Where a ramp such as a Phasor is in seconds: how long ago it "
                "began, and how long until it is through at this speed. start "
                "is 1 for the one sample it begins at.");

  PhType<PhSignalBendRampNode>("SignalBendRampNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Bend Ramp")
      .typeMeta(PhMeta::Description,
                "A ramp from 0 to 1 that is slow at first and then faster, or "
                "the other way round.")
      .property("bend", &PhSignalBendRampNode::bend,
                &PhSignalBendRampNode::setBend)
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Above 0 it is slow at first, below 0 fast, and at 0 it is as it "
            "was. What comes in at modulation is added.");

  using P = PhSignalParticleNode;
  PhType<P>("SignalParticleNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Particle Signal")
      .typeMeta(PhMeta::Description,
                "Drifts about by chance between two values for as long as a "
                "ramp lasts, and begins anew with the next. One for each "
                "channel of the ramp. alive is 1 while it does.")
      .property("minimum", &P::minimum, &P::setMinimum)
      .property("maximum", &P::maximum, &P::setMaximum)
      .property("start", &P::start, &P::setStart)
      .meta(PhMeta::Description, "Where it begins.")
      .property("startSpread", &P::startSpread, &P::setStartSpread)
      .meta(PhMeta::Description, "Up to so far to either side of it.")
      .meta(PhMeta::Min, 0.0)
      .property("speed", &P::speed, &P::setSpeed)
      .meta(PhMeta::Description, "How far it goes in a second; below 0 down.")
      .property("speedSpread", &P::speedSpread, &P::setSpeedSpread)
      .meta(PhMeta::Description, "Up to so much faster or slower.")
      .meta(PhMeta::Min, 0.0)
      .property("interval", &P::interval, &P::setInterval)
      .meta(PhMeta::Description,
            "How often it has another speed. 0 is never, until the next ramp.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .property("edge", &P::edge, &P::setEdge)
      .meta(PhMeta::Description,
            "What it does at the lowest and the highest value: turn back, come "
            "in from the other side, stay there, or end.")
      .property("seed", &P::seed, &P::setSeed)
      .meta(PhMeta::Description, "Another number, another chance.");
}
