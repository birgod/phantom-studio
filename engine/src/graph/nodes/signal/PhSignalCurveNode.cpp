#include "graph/nodes/signal/PhSignalCurveNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

namespace {

// How high the curve is at places as far from each other as these. The node
// writes them while they are read: one is the old height or the new, which is
// what drawing it while it plays is to sound like.
constexpr size_t kCells = 4096;
struct Drawn {
  std::array<std::atomic<float>, kCells + 1> heights{};
  std::atomic<uint32_t> triggers{0};

  double at(double place) const {
    place = std::clamp(place, 0.0, 1.0) * kCells;
    const auto cell = std::min(static_cast<size_t>(place), kCells - 1);
    const double from = heights[cell].load(std::memory_order_relaxed);
    const double to = heights[cell + 1].load(std::memory_order_relaxed);
    return from + (to - from) * (place - static_cast<double>(cell));
  }
};

class CurveProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const Drawn> _drawn;
  uint32_t _seen;
  struct Walk {
    double place = 1.0; // 1: it is through
    bool hasBegun = false;
    bool wasOpen = false;
    bool struck = false; // by a trigger: through without waiting
    // What it is off the curve, having been elsewhere, and how much of that is
    // made up for in a sample.
    double off = 0.0;
    double ease = 1.0;
    double level = 0.0;
  };
  std::vector<Walk> _walks; // of each channel
  int _sampleRate = 48000;

  // From here on it is at `place`, without a step.
  void go(Walk &walk, double place, double seconds) const {
    walk.place = place;
    walk.off = walk.level - _drawn->at(place);
    walk.ease = phApproach(seconds, _sampleRate);
  }
  void begin(Walk &walk, bool struck) const {
    // The first time there is nothing it was at.
    if (!walk.hasBegun)
      walk.level = _drawn->at(0.0);
    walk.hasBegun = true;
    walk.struck = struck;
    go(walk, 0.0, 0.001);
  }

public:
  explicit CurveProcessor(std::shared_ptr<const Drawn> drawn)
      : _drawn(std::move(drawn)), _seen(_drawn->triggers.load()) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
    _walks.assign(static_cast<size_t>(std::max(0, setup.outputChannels)), {});
  }

  void reset() override { std::ranges::fill(_walks, Walk{}); }

  void takeOver(PhAudioProcessor &previous) override {
    if (auto *from = dynamic_cast<CurveProcessor *>(&previous);
        from && from->_walks.size() == _walks.size()) {
      _seen = from->_seen;
      _walks.swap(from->_walks);
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort gates = block.inputPort(0);
    const PhAudioPort places = block.inputPort(1);
    const double duration = phParameter(block, 0);
    const double step = 1.0 / std::max(1.0, duration * _sampleRate);
    const double hold = phParameter(block, 1);
    const bool loops = phParameter(block, 2) != 0.0f && hold > 0.0;
    const bool held = phParameter(block, 3) != 0.0f;

    if (const uint32_t now = _drawn->triggers.load(std::memory_order_acquire);
        now != _seen) {
      _seen = now;
      for (Walk &walk : _walks)
        begin(walk, true);
    }

    const int channels =
        std::min(block.outputChannels, static_cast<int>(_walks.size()));
    for (int c = 0; c < channels; ++c) {
      const float *at =
          places.connected ? phPinChannel(block, places, c) : nullptr;
      if (at) {
        for (int f = 0; f < block.frames; ++f)
          block.output[c][f] = static_cast<float>(
              _drawn->at(std::isfinite(at[f]) ? at[f] : 0.0));
        continue;
      }
      const float *gate = phPinChannel(block, gates, c);
      Walk &walk = _walks[static_cast<size_t>(c)];
      for (int f = 0; f < block.frames; ++f) {
        const bool open = held || (gate && gate[f] > 0.0f);
        if (open && !walk.wasOpen)
          begin(walk, false);
        else if (!open && walk.wasOpen && !walk.struck && walk.place < hold)
          go(walk, hold, std::max(0.001, (1.0 - hold) * duration / 5.0));
        else if (open && !walk.struck && walk.place > hold)
          go(walk, hold, 0.005); // it was put before where it waited
        walk.wasOpen = open;
        if (!walk.hasBegun) {
          // As it begins, so that nothing jumps when it does.
          block.output[c][f] = static_cast<float>(_drawn->at(0.0));
          continue;
        }
        walk.level = _drawn->at(walk.place) + walk.off;
        block.output[c][f] = static_cast<float>(walk.level);
        walk.off -= walk.off * walk.ease;

        const double next = walk.place + step;
        if (!open || walk.struck || next < hold)
          walk.place = std::min(1.0, next);
        else if (loops)
          walk.place = std::fmod(next, hold);
        else
          walk.place = hold;
      }
    }
  }
};

} // namespace

struct PhSignalCurveNode::Impl {
  PhAnimationChannel curve;
  std::shared_ptr<Drawn> drawn = std::make_shared<Drawn>();

  void draw() {
    for (size_t i = 0; i <= kCells; ++i) {
      const auto height = static_cast<float>(
          curve.empty() ? 0.0
                        : curve.evaluate(static_cast<double>(i) / kCells));
      drawn->heights[i].store(std::isfinite(height) ? height : 0.0f,
                              std::memory_order_relaxed);
    }
  }
};

PhSignalCurveNode::PhSignalCurveNode()
    : PhSignalSettingsNode("Curve Signal", {1.0f, 1.0f, 0.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  _impl->curve.setKeys({{0.0, 0.0}, {0.1, 1.0}, {1.0, 0.0}});
  _impl->draw();
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addSignalInput("gate");
  addSignalInput("at");
  addSignalOutput("out");
}

PhSignalCurveNode::~PhSignalCurveNode() = default;

const PhAnimationChannel &PhSignalCurveNode::curve() const {
  return _impl->curve;
}
void PhSignalCurveNode::setCurve(const PhAnimationChannel &curve) {
  _impl->curve = curve;
  _impl->draw();
  notifyPropertyChanged("curve");
}

void PhSignalCurveNode::process() {
  _impl->drawn->triggers.fetch_add(1, std::memory_order_release);
}

std::unique_ptr<PhAudioProcessor>
PhSignalCurveNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<CurveProcessor>(_impl->drawn);
}

// One for each channel of the gate or of the places, whichever has more.
int PhSignalCurveNode::outputPortChannels(int, std::span<const int> inputs,
                                          int) const {
  return inputs.empty() ? 1 : std::ranges::max(inputs);
}

PH_REGISTRATION {
  using N = PhSignalCurveNode;
  PhType<N>("SignalCurveNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Curve Signal")
      .typeMeta(PhMeta::Description,
                "A drawn curve as a signal: an envelope of any shape, or a "
                "sweep. It is gone through when the gate opens, or at a pulse "
                "at trigger. With a signal at at it is a shape: its height "
                "there, from 0 to 1 across.")
      .property("curve", &N::curve, &N::setCurve)
      .meta(PhMeta::Description, "How high it is, from 0 to 1 across.")
      .property("duration", &N::duration, &N::setDuration)
      .meta(PhMeta::Description, "How long it takes from 0 to 1.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Step, 0.01)
      .property("hold", &N::hold, &N::setHold)
      .meta(PhMeta::Description,
            "How far across it waits while the gate is open. What follows is "
            "how it ends.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("loop", &N::loop, &N::setLoop)
      .meta(PhMeta::Description,
            "Goes back from hold to the beginning, rather than wait there.")
      .property("held", &N::held, &N::setHeld)
      .meta(PhMeta::Description,
            "Opens the gate from the graph, for as long as it is on.");
}
