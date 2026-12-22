#include "graph/nodes/music/PhRhythmNode.hpp"

#include "audio/PhMusicalText.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

struct PhRhythmNode::Impl {
  std::string every;
};

namespace {

std::vector<float> withOwn(const std::string &every,
                           std::initializer_list<float> own) {
  const PhMusicalLength length =
      PhMusicalLength::parse(every).value_or(PhMusicalLength{});
  std::vector<float> settings{static_cast<float>(length.amount),
                              static_cast<float>(length.unit), 0.5f, 0.0f};
  settings.insert(settings.end(), own);
  return settings;
}

} // namespace

PhRhythmNode::PhRhythmNode(const std::string &name, const std::string &every,
                           std::initializer_list<float> own)
    : PhSignalSettingsNode(name, withOwn(every, own)),
      _impl(std::make_unique<Impl>()) {
  _impl->every = every;
}

PhRhythmNode::~PhRhythmNode() = default;

const std::string &PhRhythmNode::every() const { return _impl->every; }

void PhRhythmNode::setEvery(const std::string &every) {
  if (_impl->every == every)
    return;
  _impl->every = every;
  if (const auto length = PhMusicalLength::parse(every)) {
    setSetting(kAmount, static_cast<float>(length->amount), 1e-3f, 1e4f,
               "every");
    setSetting(kUnit, static_cast<float>(length->unit), 0.0f, 2.0f, "every");
  }
  notifyPropertyChanged("every");
}

std::string PhRhythmNode::everyOptions() const {
  return PhMusicalLength::options();
}

void PhRhythmProcessor::prepare(const PhAudioProcessSetup &setup) {
  _sampleRate = std::max(1, setup.sampleRate);
}

void PhRhythmProcessor::takeOver(PhAudioProcessor &previous) {
  if (const auto *from = dynamic_cast<PhRhythmProcessor *>(&previous)) {
    _grid = from->_grid;
    _ends = from->_ends;
  }
}

void PhRhythmProcessor::play(int offset, int number, float velocity,
                             PhAudioEventList &out, double steps) {
  PhAudioEvent event;
  event.offset = offset;
  event.number = static_cast<int16_t>(std::clamp(number, 0, 127));
  event.note = phNextNote();
  event.value = std::clamp(velocity, 0.0f, 1.0f);
  out.add(event);
  event.type = PhAudioEventType::NoteOff;
  event.value = 0.0f;
  // Whole steps, and of the last of them the part that is held.
  const double quarters = (steps - 1.0 + _gate) * _step;
  const auto length = static_cast<int64_t>(
      std::max(1.0, std::round(quarters / _transport.perFrame)));
  if (!_ends.add(event, _transport.frame + offset + length)) {
    event.offset = _frames - 1;
    out.add(event);
  }
}

void PhRhythmProcessor::process(const PhAudioProcessBlock &block) {
  PhAudioEventList *out = block.eventsOut();
  if (!out)
    return;
  _transport = block.transport;
  _frames = block.frames;
  PhMusicalLength length;
  length.amount = phParameter(block, PhRhythmNode::kAmount);
  length.unit = static_cast<PhMusicalLength::Unit>(
      static_cast<int>(phParameter(block, PhRhythmNode::kUnit)));
  _step = std::max(1e-3, length.quarters(_transport, _sampleRate));
  _gate = phParameter(block, PhRhythmNode::kGate);

  const bool breaks = _grid.isBroken(_transport);
  if (breaks)
    _ends.end(0, *out);
  onBlock(block, breaks);
  _grid.walk(
      _transport, block.frames, _step, phParameter(block, PhRhythmNode::kSwing),
      [&](int64_t line, int offset) { onStep(block, line, offset, *out); });
  _ends.run(_transport.frame, block.frames, *out);
}

PH_REGISTRATION {
  PhType<PhRhythmNode>("RhythmNode")
      .module("Graph")
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::Description,
                "A node that plays in time with the musical clock.")
      .method("everyOptions", &PhRhythmNode::everyOptions)
      .property("every", &PhRhythmNode::every, &PhRhythmNode::setEvery)
      .meta(PhMeta::OptionsMethod, "everyOptions")
      .meta(PhMeta::Description,
            "How long a step is: 1/8, 1/8t for a triplet, 1/4. for a dotted "
            "one, 2 bars, or 250 ms.")
      .property("gate", &PhRhythmNode::gate, &PhRhythmNode::setGate)
      .meta(PhMeta::Description, "How much of its step a note is held.")
      .meta(PhMeta::Min, 0.01)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("swing", &PhRhythmNode::swing, &PhRhythmNode::setSwing)
      .meta(PhMeta::Description,
            "How late every second step is: 0.33 is a triplet's swing.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 0.75)
      .meta(PhMeta::Step, 0.01);
}
