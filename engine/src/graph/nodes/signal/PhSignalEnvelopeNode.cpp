#include "graph/nodes/signal/PhSignalEnvelopeNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace {

using Triggers = std::atomic<uint32_t>;

class EnvelopeProcessor : public PhAudioProcessor {
private:
  enum class Stage { Away, Attack, Hold };

  std::shared_ptr<const Triggers> _triggers;
  uint32_t _seen;
  Stage _stage = Stage::Away;
  bool _wasOpen = false;
  bool _struck = false; // by a trigger: away once it is up
  double _level = 0.0;
  int _sampleRate = 48000;

  // A curve that is all but there in `seconds`.
  double fall(float seconds) const {
    return phApproach(seconds / 5.0, _sampleRate);
  }

public:
  explicit EnvelopeProcessor(std::shared_ptr<const Triggers> triggers)
      : _triggers(std::move(triggers)), _seen(_triggers->load()) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }

  void reset() override {
    _stage = Stage::Away;
    _wasOpen = false;
    _level = 0.0;
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<EnvelopeProcessor *>(&previous)) {
      _seen = from->_seen;
      _stage = from->_stage;
      _wasOpen = from->_wasOpen;
      _struck = from->_struck;
      _level = from->_level;
    }
  }

  void process(const PhAudioProcessBlock &block) override {
    const float *gate = phPinChannel(block, block.inputPort(0), 0);
    const bool held = phParameter(block, 4) != 0.0f;
    const double rise =
        1.0 /
        std::max(1.0, static_cast<double>(phParameter(block, 0)) * _sampleRate);
    const double decay = fall(phParameter(block, 1));
    const double sustain = phParameter(block, 2);
    const double release = fall(phParameter(block, 3));

    if (const uint32_t now = _triggers->load(std::memory_order_acquire);
        now != _seen) {
      _seen = now;
      _stage = Stage::Attack;
      _struck = true;
    }

    for (int f = 0; f < block.frames; ++f) {
      const bool open = held || (gate && gate[f] > 0.0f);
      if (open && !_wasOpen) {
        _stage = Stage::Attack;
        _struck = false;
      }
      if (!open && !_struck)
        _stage = Stage::Away;
      _wasOpen = open;

      switch (_stage) {
      case Stage::Attack:
        _level += rise;
        if (_level >= 1.0) {
          _level = 1.0;
          _stage = open ? Stage::Hold : Stage::Away;
          _struck = false;
        }
        break;
      case Stage::Hold:
        _level += (sustain - _level) * decay;
        break;
      case Stage::Away:
        _level -= _level * release;
        if (_level < 1e-5)
          _level = 0.0;
        break;
      }
      const auto value = static_cast<float>(_level);
      for (int c = 0; c < block.outputChannels; ++c)
        block.output[c][f] = value;
    }
  }
};

} // namespace

struct PhSignalEnvelopeNode::Impl {
  std::shared_ptr<Triggers> triggers = std::make_shared<Triggers>(0);
};

PhSignalEnvelopeNode::PhSignalEnvelopeNode()
    : PhSignalSettingsNode("Envelope", {0.01f, 0.1f, 0.7f, 0.3f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addSignalInput("gate");
  addSignalOutput("out");
}

PhSignalEnvelopeNode::~PhSignalEnvelopeNode() = default;

void PhSignalEnvelopeNode::process() {
  _impl->triggers->fetch_add(1, std::memory_order_release);
}

std::unique_ptr<PhAudioProcessor>
PhSignalEnvelopeNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<EnvelopeProcessor>(_impl->triggers);
}

int PhSignalEnvelopeNode::outputChannels(int, int) const { return 1; }

PH_REGISTRATION {
  PhType<PhSignalEnvelopeNode>("SignalEnvelopeNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "How a note rises and falls, 0 to 1: multiply a sound by it. "
                "It is held while the gate is above 0; a pulse at trigger is a "
                "note with no length.")
      .property("attack", &PhSignalEnvelopeNode::attack,
                &PhSignalEnvelopeNode::setAttack)
      .meta(PhMeta::Description, "How long it takes to rise.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.01)
      .property("decay", &PhSignalEnvelopeNode::decay,
                &PhSignalEnvelopeNode::setDecay)
      .meta(PhMeta::Description, "How long it then takes to fall to sustain.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.01)
      .property("sustain", &PhSignalEnvelopeNode::sustain,
                &PhSignalEnvelopeNode::setSustain)
      .meta(PhMeta::Description, "Where it stays while the gate is open.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("release", &PhSignalEnvelopeNode::release,
                &PhSignalEnvelopeNode::setRelease)
      .meta(PhMeta::Description, "How long it takes to fall away afterwards.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 60.0)
      .meta(PhMeta::Step, 0.01)
      .property("held", &PhSignalEnvelopeNode::held,
                &PhSignalEnvelopeNode::setHeld)
      .meta(PhMeta::Description,
            "Opens the gate from the graph, for as long as it is on.");
}
