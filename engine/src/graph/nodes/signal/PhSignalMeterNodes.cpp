#include "graph/nodes/signal/PhSignalMeterNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace {

struct Reading {
  std::atomic<float> value{0.0f};
  std::atomic<float> rms{0.0f};
  std::atomic<float> peak{0.0f}; // since the graph last took it
  std::atomic<uint32_t> blocks{0};

  void clear() {
    value.store(0.0f);
    rms.store(0.0f);
    peak.store(0.0f);
  }
};

class ReadingProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Reading> _reading;
  double _square = 0.0;
  int _sampleRate = 48000;

public:
  explicit ReadingProcessor(std::shared_ptr<Reading> reading)
      : _reading(std::move(reading)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void reset() override { _square = 0.0; }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<ReadingProcessor *>(&previous))
      _square = from->_square;
  }

  void process(const PhAudioProcessBlock &block) override {
    if (block.inputChannels <= 0 || block.frames <= 0)
      return;
    const double pull = phApproach(phParameter(block, 0), _sampleRate);
    float peak = 0.0f;
    for (int f = 0; f < block.frames; ++f) {
      double square = 0.0;
      for (int c = 0; c < block.inputChannels; ++c) {
        const float x = block.input[c][f];
        peak = std::max(peak, std::abs(x));
        square += static_cast<double>(x) * x;
      }
      square /= block.inputChannels;
      if (std::isfinite(square))
        _square += (square - _square) * pull;
    }
    _reading->value.store(block.input[0][block.frames - 1],
                          std::memory_order_relaxed);
    _reading->rms.store(static_cast<float>(std::sqrt(_square)),
                        std::memory_order_relaxed);
    float had = _reading->peak.load(std::memory_order_relaxed);
    while (peak > had && !_reading->peak.compare_exchange_weak(
                             had, peak, std::memory_order_relaxed)) {
    }
    _reading->blocks.fetch_add(1, std::memory_order_release);
  }
};

struct Crossings {
  std::atomic<uint32_t> rises{0};
  std::atomic<uint32_t> falls{0};
  std::atomic<bool> above{false};
};

class ThresholdProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Crossings> _crossings;

public:
  explicit ThresholdProcessor(std::shared_ptr<Crossings> crossings)
      : _crossings(std::move(crossings)) {}

  void process(const PhAudioProcessBlock &block) override {
    const float rises = phParameter(block, 0);
    const float falls = rises - phParameter(block, 1);
    bool above = _crossings->above.load(std::memory_order_relaxed);
    for (int f = 0; f < block.frames && block.inputChannels > 0; ++f) {
      float level = block.input[0][f];
      for (int c = 1; c < block.inputChannels; ++c)
        level = std::max(level, block.input[c][f]);
      if (!above && level > rises) {
        above = true;
        _crossings->rises.fetch_add(1, std::memory_order_relaxed);
      } else if (above && level <= falls) {
        above = false;
        _crossings->falls.fetch_add(1, std::memory_order_relaxed);
      }
    }
    _crossings->above.store(above, std::memory_order_release);
  }
};

} // namespace

struct PhSignalToValueNode::Impl {
  std::shared_ptr<Reading> reading = std::make_shared<Reading>();
  uint32_t blocks = 0;
  float peak = 0.0f;
};

PhSignalToValueNode::PhSignalToValueNode()
    : PhSignalSettingsNode("Signal to Value", {0.05f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addSignalInput("in");
  addOutput("value", "number");
  addOutput("rms", "number");
  addOutput("peak", "number");
}

PhSignalToValueNode::~PhSignalToValueNode() = default;

void PhSignalToValueNode::onStart() {
  _impl->reading->clear();
  _impl->peak = 0.0f;
}

void PhSignalToValueNode::process() {
  Reading &reading = *_impl->reading;
  // With no block since the last frame, the peak is still the one it was.
  if (const uint32_t blocks = reading.blocks.load(std::memory_order_acquire);
      blocks != _impl->blocks) {
    _impl->blocks = blocks;
    _impl->peak = reading.peak.exchange(0.0f, std::memory_order_relaxed);
  }
  findOutput("value")->setValue(
      static_cast<double>(reading.value.load(std::memory_order_relaxed)));
  findOutput("rms")->setValue(
      static_cast<double>(reading.rms.load(std::memory_order_relaxed)));
  findOutput("peak")->setValue(static_cast<double>(_impl->peak));
}

std::unique_ptr<PhAudioProcessor>
PhSignalToValueNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ReadingProcessor>(_impl->reading);
}

struct PhSignalThresholdNode::Impl {
  std::shared_ptr<Crossings> crossings = std::make_shared<Crossings>();
  uint32_t rises = 0;
  uint32_t falls = 0;
  uint64_t rosePulse = 0;
  uint64_t fellPulse = 0;
};

PhSignalThresholdNode::PhSignalThresholdNode()
    : PhSignalSettingsNode("Threshold", {0.5f, 0.1f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addSignalInput("in");
  addExecOutput("rose");
  addExecOutput("fell");
  addOutput("above", "bool");
}

PhSignalThresholdNode::~PhSignalThresholdNode() = default;

void PhSignalThresholdNode::onStart() {
  _impl->rises = _impl->crossings->rises.load();
  _impl->falls = _impl->crossings->falls.load();
  _impl->crossings->above.store(false);
}

void PhSignalThresholdNode::process() {
  const Crossings &crossings = *_impl->crossings;
  findOutput("above")->setValue(
      crossings.above.load(std::memory_order_acquire));
  if (const uint32_t rises = crossings.rises.load(); rises != _impl->rises) {
    _impl->rises = rises;
    findOutput("rose")->setValue(++_impl->rosePulse);
  }
  if (const uint32_t falls = crossings.falls.load(); falls != _impl->falls) {
    _impl->falls = falls;
    findOutput("fell")->setValue(++_impl->fellPulse);
  }
}

std::unique_ptr<PhAudioProcessor>
PhSignalThresholdNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ThresholdProcessor>(_impl->crossings);
}

PH_REGISTRATION {
  PhType<PhSignalToValueNode>("SignalToValueNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A signal as numbers of the graph, each frame: what it is just "
                "now, how loud it is, and how high it went since the last.")
      .property("window", &PhSignalToValueNode::window,
                &PhSignalToValueNode::setWindow)
      .meta(PhMeta::Description,
            "Over how long rms is taken: longer is steadier.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.01);

  PhType<PhSignalThresholdNode>("SignalThresholdNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Fires when a signal rises above a threshold, and when it "
                "falls back below. Every crossing is seen, however short.")
      .property("threshold", &PhSignalThresholdNode::threshold,
                &PhSignalThresholdNode::setThreshold)
      .meta(PhMeta::Description, "What it has to rise above.")
      .meta(PhMeta::Step, 0.01)
      .property("hysteresis", &PhSignalThresholdNode::hysteresis,
                &PhSignalThresholdNode::setHysteresis)
      .meta(PhMeta::Description,
            "How far below the threshold it has to fall before it can rise "
            "again, so that it does not flutter.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01);
}
