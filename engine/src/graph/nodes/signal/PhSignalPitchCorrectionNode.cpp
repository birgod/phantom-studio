#include "graph/nodes/signal/PhSignalPitchCorrectionNode.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioTuner.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <vector>

namespace {

class PitchCorrectionProcessor : public PhAudioProcessor {
private:
  double _lowest, _highest;
  int _channels = 0;
  PhAudioTuner _tuner;
  std::vector<const float *> _input;
  // How many times each key is held: two instruments may hold the same.
  std::array<uint8_t, 128> _held{};

public:
  PitchCorrectionProcessor(double lowest, double highest)
      : _lowest(lowest), _highest(highest) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _channels = std::max(0, setup.outputChannels);
    _tuner.prepare(_channels, setup.sampleRate, _lowest, _highest);
    _input.assign(static_cast<size_t>(_channels), nullptr);
  }
  void reset() override { _tuner.reset(); }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<PitchCorrectionProcessor *>(&previous);
    if (!from)
      return;
    _held = from->_held;
    _tuner.takeOver(from->_tuner);
  }

  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels != _channels)
      return;
    for (const PhAudioEvent &event : block.eventsIn()) {
      if (event.type == PhAudioEventType::Silence)
        _held.fill(0);
      if (event.number < 0 || event.number > 127)
        continue;
      uint8_t &held = _held[static_cast<size_t>(event.number)];
      if (event.type == PhAudioEventType::NoteOn && held < 255)
        ++held;
      else if (event.type == PhAudioEventType::NoteOff && held > 0)
        --held;
    }
    PhAudioTuner::Settings settings;
    const unsigned keys = phMusicalScaleKeys(
        static_cast<PhMusicalScale>(static_cast<int>(phParameter(block, 0))));
    const int root = std::clamp(static_cast<int>(phParameter(block, 1)), 0, 11);
    settings.keys =
        static_cast<uint16_t>((keys << root | keys >> (12 - root)) & 0xfffu);
    for (size_t key = 0; key < _held.size(); ++key)
      settings.held[key] = _held[key] > 0;
    settings.amount = phParameter(block, 2);
    settings.seconds = phParameter(block, 3) * 0.001;
    settings.concert = std::max(phParameter(block, 4), 1.0f);
    for (int c = 0; c < _channels; ++c)
      _input[static_cast<size_t>(c)] =
          phPinChannel(block, block.inputPort(0), c);
    _tuner.process(_input.data(), block.output, block.frames, settings);
  }
};

} // namespace

PhSignalPitchCorrectionNode::PhSignalPitchCorrectionNode()
    : PhSignalSettingsNode("Pitch Correction",
                           {0.0f, 0.0f, 1.0f, 40.0f, 440.0f}) {
  addSignalInput("in");
  addEventInput("notes");
  addSignalOutput("out");
}

void PhSignalPitchCorrectionNode::setLowest(float hertz) {
  if (!std::isfinite(hertz))
    return;
  hertz = std::clamp(hertz, 40.0f, 1000.0f);
  if (_lowest == hertz)
    return;
  _lowest = hertz;
  notifyPropertyChanged("lowest");
}
void PhSignalPitchCorrectionNode::setHighest(float hertz) {
  if (!std::isfinite(hertz))
    return;
  hertz = std::clamp(hertz, 100.0f, 2500.0f);
  if (_highest == hertz)
    return;
  _highest = hertz;
  notifyPropertyChanged("highest");
}
void PhSignalPitchCorrectionNode::setCompensate(bool compensate) {
  if (_compensate == compensate)
    return;
  _compensate = compensate;
  notifyPropertyChanged("compensate");
}

int PhSignalPitchCorrectionNode::latency(
    const PhAudioProcessSetup &setup) const {
  return _compensate ? PhAudioTuner::latencyFor(setup.sampleRate, _lowest) : 0;
}

uint64_t PhSignalPitchCorrectionNode::processorSignature() const {
  uint64_t bits = std::bit_cast<uint32_t>(_lowest);
  bits = bits << 32 | std::bit_cast<uint32_t>(_highest);
  return bits ^ (_compensate ? 1u : 0u);
}

std::unique_ptr<PhAudioProcessor> PhSignalPitchCorrectionNode::createProcessor(
    const PhAudioProcessSetup &) const {
  return std::make_unique<PitchCorrectionProcessor>(_lowest, _highest);
}

PH_REGISTRATION {
  using N = PhSignalPitchCorrectionNode;
  PhType<N>("SignalPitchCorrectionNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Puts a voice in tune, or an instrument that plays one note at "
                "a time: onto the nearest note of the scale, or, while any are "
                "held at notes, of those. It is the same voice, only higher or "
                "lower; breath and consonants are left alone.")
      .property("scale", &N::scale, &N::setScale)
      .meta(PhMeta::Description, "The notes it may be put on.")
      .property("root", &N::root, &N::setRoot)
      .meta(PhMeta::Description, "What the scale begins on: 0 is C, 11 is B.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 11)
      .property("amount", &N::amount, &N::setAmount)
      .meta(PhMeta::Description,
            "How much of the way to the note it goes. 0 leaves it as it was.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Widget, "slider")
      .property("time", &N::time, &N::setTime)
      .meta(PhMeta::Description,
            "How long it takes to get there. 0 is at once, which sounds like a "
            "machine; longer leaves slides and vibrato as they were sung.")
      .meta(PhMeta::Unit, "ms")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 2000.0)
      .property("concertPitch", &N::concertPitch, &N::setConcertPitch)
      .meta(PhMeta::Description, "What the others are tuned to: the A.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 400.0)
      .meta(PhMeta::Max, 480.0)
      .property("lowest", &N::lowest, &N::setLowest)
      .meta(PhMeta::Description,
            "The lowest note there is to hear. What comes out is late by about "
            "four rounds of it: 50 ms at 80 Hz and half of that at 160, which "
            "will do for a high voice.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 40.0)
      .meta(PhMeta::Max, 1000.0)
      .property("highest", &N::highest, &N::setHighest)
      .meta(PhMeta::Description, "What is higher is left as it is.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 100.0)
      .meta(PhMeta::Max, 2500.0)
      .property("compensate", &N::isCompensated, &N::setCompensate)
      .meta(PhMeta::Description,
            "Whether what is wired around it waits for it, so that both are "
            "heard at once. Off, the rest of the patch is as quick as it can "
            "be, which is for singing along with it.");
}
