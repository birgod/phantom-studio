#include "graph/nodes/music/PhVoiceSignalNodes.hpp"

#include "audio/dsp/PhAudioMath.hpp"
#include "graph/PhGraphMeta.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>

namespace {

class VoiceNumberProcessor : public PhAudioProcessor {
private:
  float _number = 1.0f;
  float _position = 0.0f;

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _number = static_cast<float>(setup.voice + 1);
    _position = setup.voices > 1
                    ? 2.0f * static_cast<float>(setup.voice) /
                              static_cast<float>(setup.voices - 1) -
                          1.0f
                    : 0.0f;
  }
  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels < 2)
      return;
    std::fill_n(block.output[0], block.frames, _number);
    std::fill_n(block.output[1], block.frames, _position);
  }
};

class ControlProcessor : public PhAudioProcessor {
private:
  bool _moved = false;
  float _target = 0.0f;
  double _value = 0.0;
  bool _started = false;
  int _sampleRate = 48000;

  bool isIt(const PhAudioEvent &event, PhPlayedControl control,
            int number) const {
    switch (control) {
    case PhPlayedControl::Controller:
      return event.type == PhAudioEventType::Control && event.number == number;
    case PhPlayedControl::Pressure:
      return event.type == PhAudioEventType::Pressure;
    case PhPlayedControl::PitchBend:
      return event.type == PhAudioEventType::PitchBend;
    }
    return false;
  }

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<ControlProcessor *>(&previous)) {
      _moved = from->_moved;
      _target = from->_target;
      _value = from->_value;
      _started = from->_started;
    }
  }
  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels < 1)
      return;
    const auto control =
        static_cast<PhPlayedControl>(static_cast<int>(phParameter(block, 0)));
    const auto number = static_cast<int>(phParameter(block, 1));
    // Two thirds of the way is a third of the time it takes to be there.
    const double pull = phApproach(phParameter(block, 3) / 3.0, _sampleRate);
    if (!_moved)
      _target = phParameter(block, 2);
    if (!_started)
      _value = _target;
    _started = true;

    const PhAudioEventList &events = block.eventsIn();
    size_t next = 0;
    for (int f = 0; f < block.frames; ++f) {
      while (next < events.size() && events[next].offset <= f)
        if (const PhAudioEvent &event = events[next++];
            isIt(event, control, number)) {
          _moved = true;
          _target = event.value;
        }
      _value += (_target - _value) * pull;
      block.output[0][f] = static_cast<float>(_value);
    }
  }
};

} // namespace

PhVoiceNumberNode::PhVoiceNumberNode() : PhSignalGraphNode("Voice Number") {
  setExecutionPolicy(PhGraphExecutionPolicy::Manual);
  addSignalOutput("number");
  addSignalOutput("position");
}

std::unique_ptr<PhAudioProcessor>
PhVoiceNumberNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<VoiceNumberProcessor>();
}

int PhVoiceNumberNode::outputChannels(int, int) const { return 1; }

PhControlToSignalNode::PhControlToSignalNode()
    : PhSignalSettingsNode("Control to Signal", {0.0f, 1.0f, 0.0f, 0.02f}) {
  addEventInput("notes");
  addSignalOutput("out");
}

void PhControlToSignalNode::setControl(PhPlayedControl control) {
  if (_control == control)
    return;
  _control = control;
  setSetting(0, static_cast<float>(control), 0.0f, 2.0f, "control");
}

std::unique_ptr<PhAudioProcessor>
PhControlToSignalNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ControlProcessor>();
}

int PhControlToSignalNode::outputChannels(int, int) const { return 1; }

PH_REGISTRATION {
  PhType<PhVoiceNumberNode>("VoiceNumberNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Which of the voices this is, in a Voices: its number from 1, "
                "and its position among them from -1 to 1, to put each in a "
                "place or a tuning of its own.");

  PhEnum<PhPlayedControl>("PlayedControl")
      .module("Graph")
      .value("Controller", PhPlayedControl::Controller)
      .value("Pressure", PhPlayedControl::Pressure)
      .value("PitchBend", PhPlayedControl::PitchBend);

  PhType<PhControlToSignalNode>("ControlToSignalNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A knob, the pressure on a key or the pitch wheel, as a "
                "signal. In a Voices each note has its own.")
      .property("control", &PhControlToSignalNode::control,
                &PhControlToSignalNode::setControl)
      .meta(PhMeta::Description, "What is listened to.")
      .property("number", &PhControlToSignalNode::number,
                &PhControlToSignalNode::setNumber)
      .meta(PhMeta::Description, "Which controller: 1 is the mod wheel.")
      .meta(PhMeta::EditorVisibleWhen, "control")
      .meta(PhMeta::EditorVisibleEquals, PhPlayedControl::Controller)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .property("initial", &PhControlToSignalNode::initial,
                &PhControlToSignalNode::setInitial)
      .meta(PhMeta::Description, "What it is until it is moved.")
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("smoothing", &PhControlToSignalNode::smoothing,
                &PhControlToSignalNode::setSmoothing)
      .meta(PhMeta::Description, "How long it takes to get to where it is put.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.01);
}
