#include "PhMidiNodes.hpp"

#include <core/PhHostClock.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMidiDeviceResource.hpp"

#include <algorithm>
#include <cmath>

namespace {
// Presses waiting their turn at an "any note" node.
constexpr size_t kMostWaiting = 256;
} // namespace

// ── Listening ──────────────────────────────────────────────────────────────

PhMidiListenNode::PhMidiListenNode() : PhSensorNode(PhMidiSensor::kKind) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
}

void PhMidiListenNode::setChannel(int channel) {
  channel = std::clamp(channel, 0, 16);
  if (_channel == channel)
    return;
  _channel = channel;
  notifyPropertyChanged("channel");
}

void PhMidiListenNode::setLearn(bool learn) {
  if (_learn == learn)
    return;
  _learn = learn;
  notifyPropertyChanged("learn");
}

void PhMidiListenNode::onStart() {
  PhSensorNode::onStart();
  _startNs = PhHostClock::now();
}

std::vector<PhMidiMessage> PhMidiListenNode::take() {
  std::vector<PhMidiMessage> messages;
  const auto sensor = current<PhMidiSensor>();
  if (takeNew(sensor))
    for (const auto &frame : sensor->since(lastTaken()))
      if (frame->stamp.hostTimeNs >= _startNs)
        messages.push_back(frame->message);
  return messages;
}

// ── A knob ─────────────────────────────────────────────────────────────────

PhMidiControlNode::PhMidiControlNode() {
  setName("MIDI Control");
  addOutput("value", "number");
  addExecOutput("changed");
}

PhMidiType PhMidiControlNode::type() const {
  switch (_kind) {
  case PhMidiControlKind::PitchBend:
    return PhMidiType::PitchBend;
  case PhMidiControlKind::Pressure:
    return PhMidiType::ChannelPressure;
  default:
    return PhMidiType::Control;
  }
}

void PhMidiControlNode::setKind(PhMidiControlKind kind) {
  if (_kind == kind)
    return;
  _kind = kind;
  notifyPropertyChanged("kind");
}

void PhMidiControlNode::setNumber(int number) {
  number = std::clamp(number, 0, 127);
  if (_number == number)
    return;
  _number = number;
  notifyPropertyChanged("number");
}

void PhMidiControlNode::setMinimum(float minimum) {
  if (_minimum == minimum)
    return;
  _minimum = minimum;
  notifyPropertyChanged("minimum");
}

void PhMidiControlNode::setMaximum(float maximum) {
  if (_maximum == maximum)
    return;
  _maximum = maximum;
  notifyPropertyChanged("maximum");
}

void PhMidiControlNode::setInitial(float initial) {
  if (_initial == initial)
    return;
  _initial = initial;
  notifyPropertyChanged("initial");
}

void PhMidiControlNode::process() {
  bool changed = false;
  for (const PhMidiMessage &m : take()) {
    if (learn()) {
      if (m.type == PhMidiType::Control)
        setKind(PhMidiControlKind::Controller);
      else if (m.type == PhMidiType::PitchBend)
        setKind(PhMidiControlKind::PitchBend);
      else if (m.type == PhMidiType::ChannelPressure)
        setKind(PhMidiControlKind::Pressure);
      else
        continue; // a key is no knob
      if (m.type == PhMidiType::Control)
        setNumber(m.number);
      setChannel(m.channel);
      setLearn(false);
    }
    changed =
        changed || (m.type == type() && isChannel(m) &&
                    (m.type != PhMidiType::Control || m.number == _number));
  }
  // The device's memory rather than the message's value: it also knows where
  // the knob was left before this node was there.
  const auto *midi = dynamic_cast<const PhMidiDeviceResource *>(device().get());
  const auto level =
      midi ? midi->heard(type(), channel(), _number) : std::nullopt;
  findOutput("value")->setValue(
      level ? _minimum + *level * (_maximum - _minimum) : _initial);
  if (changed)
    trigger("changed");
}

// ── A key ──────────────────────────────────────────────────────────────────

PhMidiNoteNode::PhMidiNoteNode() {
  setName("MIDI Note");
  addOutput("on", "bool");
  addOutput("velocity", "number");
  addOutput("number", "number");
  addExecOutput("pressed");
  addExecOutput("released");
}

void PhMidiNoteNode::setNote(int note) {
  note = std::clamp(note, -1, 127);
  if (_note == note)
    return;
  _note = note;
  _waiting.clear();
  _on = false;
  notifyPropertyChanged("note");
}

void PhMidiNoteNode::onStart() {
  PhMidiListenNode::onStart();
  _waiting.clear();
  _number = -1;
  _velocity = 0.0f;
  _on = false;
}

void PhMidiNoteNode::process() {
  for (const PhMidiMessage &m : take()) {
    if (m.type != PhMidiType::NoteOn && m.type != PhMidiType::NoteOff)
      continue;
    if (learn() && m.type == PhMidiType::NoteOn) {
      setNote(m.number);
      setChannel(m.channel);
      setLearn(false);
    }
    if (isChannel(m) && (_note < 0 || m.number == _note))
      _waiting.push_back(m);
  }
  while (_waiting.size() > kMostWaiting)
    _waiting.pop_front();

  bool pressed = false;
  bool released = false;
  while (!_waiting.empty()) {
    const PhMidiMessage m = _waiting.front();
    _waiting.pop_front();
    _number = m.number;
    _on = m.type == PhMidiType::NoteOn;
    if (_on)
      _velocity = m.level();
    (_on ? pressed : released) = true;
    if (_note < 0)
      break; // the next has its own step
  }
  findOutput("on")->setValue(_on);
  findOutput("velocity")->setValue(_velocity);
  findOutput("number")->setValue(_number < 0 ? PhVariant()
                                             : PhVariant(_number));
  if (pressed)
    trigger("pressed");
  if (released)
    trigger("released");
}

// ── Playing ────────────────────────────────────────────────────────────────

PhMidiSendNode::PhMidiSendNode() {
  setName("MIDI Send");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("send");
  addInput("value", "number");
  addInput("number", "number");
}

PhMidiSendNode::~PhMidiSendNode() = default;

PhRef<PhMidiDeviceResource> PhMidiSendNode::device() const { return _device; }

void PhMidiSendNode::setDevice(PhRef<PhMidiDeviceResource> device) {
  if (_device.shared() == device.shared())
    return;
  letGo();
  _device = device.shared();
  notifyPropertyChanged("device");
}

void PhMidiSendNode::setKind(PhMidiSendKind kind) {
  if (_kind == kind)
    return;
  letGo();
  _kind = kind;
  notifyPropertyChanged("kind");
}

void PhMidiSendNode::setChannel(int channel) {
  channel = std::clamp(channel, 1, 16);
  if (_channel == channel)
    return;
  letGo();
  _channel = channel;
  notifyPropertyChanged("channel");
}

void PhMidiSendNode::setNumber(int number) {
  number = std::clamp(number, 0, 127);
  if (_number == number)
    return;
  letGo();
  _number = number;
  notifyPropertyChanged("number");
}

void PhMidiSendNode::onStart() {
  _told.reset();
  _seenSend = findInput("send")->revision();
}

void PhMidiSendNode::onStop() { letGo(); }

// A note this node holds; and whatever it told is no longer what it tells.
void PhMidiSendNode::letGo() {
  if (auto *device = _device.get();
      device && _told && _told->type == PhMidiType::NoteOn)
    device->send({PhMidiType::NoteOff, _told->channel, _told->number, 0});
  _told.reset();
}

std::optional<PhMidiMessage> PhMidiSendNode::wanted() {
  PhMidiMessage m;
  m.channel = _channel;
  m.number = _number;
  if (const PhVariant number = findInput("number")->value();
      number.isValid() && number.isNumeric())
    m.number =
        static_cast<int>(std::lround(std::clamp(number.toReal(), 0.0, 127.0)));
  if (_kind == PhMidiSendKind::Program) {
    m.type = PhMidiType::Program;
    return m;
  }
  const PhVariant value = findInput("value")->value();
  if (!value.isValid())
    return std::nullopt;
  const float level = static_cast<float>(value.toReal());
  switch (_kind) {
  case PhMidiSendKind::Note:
    m.type = level > 0.0f ? PhMidiType::NoteOn : PhMidiType::NoteOff;
    m.value =
        level > 0.0f ? std::max(1, PhMidiMessage::valueOf(m.type, level)) : 0;
    break;
  case PhMidiSendKind::PitchBend:
    m.type = PhMidiType::PitchBend;
    m.number = 0;
    m.value = PhMidiMessage::valueOf(m.type, level);
    break;
  default:
    m.type = PhMidiType::Control;
    m.value = PhMidiMessage::valueOf(m.type, level);
    break;
  }
  return m;
}

void PhMidiSendNode::process() {
  const uint64_t pulse = findInput("send")->revision();
  const bool asked = pulse != _seenSend;
  _seenSend = pulse;
  auto *device = _device.get();
  const auto message = wanted();
  if (!device || !message)
    return;
  if (!asked && _told == message)
    return;
  const bool held = _told && _told->type == PhMidiType::NoteOn;
  if (message->type == PhMidiType::NoteOn && held) {
    // How hard a held note is pressed does not strike it again.
    if (!asked && _told->number == message->number)
      return;
    letGo();
  }
  // The key that was struck is the one let go, whatever number is wanted now.
  if (message->type == PhMidiType::NoteOff) {
    if (held)
      letGo();
    _told = message;
    return;
  }
  // Not while there is no port: it is told once there is.
  if (device->send(*message))
    _told = message;
}

PH_REGISTRATION {
  PhEnum<PhMidiControlKind>("MidiControlKind")
      .module("MIDI")
      .value("Controller", PhMidiControlKind::Controller)
      .value("PitchBend", PhMidiControlKind::PitchBend)
      .value("Pressure", PhMidiControlKind::Pressure);
  PhEnum<PhMidiSendKind>("MidiSendKind")
      .module("MIDI")
      .value("Note", PhMidiSendKind::Note)
      .value("Controller", PhMidiSendKind::Controller)
      .value("PitchBend", PhMidiSendKind::PitchBend)
      .value("Program", PhMidiSendKind::Program);

  PhType<PhMidiListenNode>("MidiListenNode")
      .module("MIDI")
      .base<PhSensorNode>()
      .property("learn", &PhMidiListenNode::learn, &PhMidiListenNode::setLearn)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Turn on, then move the knob or press the key: the node takes it "
            "on. Works while the graph runs.")
      .property("channel", &PhMidiListenNode::channel,
                &PhMidiListenNode::setChannel)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 16)
      .meta(PhMeta::Description, "The MIDI channel, 1 to 16. 0 is any.");

  PhType<PhMidiControlNode>("MidiControlNode")
      .module("MIDI")
      .constructor<>()
      .base<PhMidiListenNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "MIDI Control")
      .property("kind", &PhMidiControlNode::kind, &PhMidiControlNode::setKind)
      .meta(PhMeta::Description,
            "A controller (a knob, a fader, a pedal), the pitch wheel, or "
            "how hard the keys are pressed.")
      .property("number", &PhMidiControlNode::number,
                &PhMidiControlNode::setNumber)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::EditorVisibleWhen, "kind")
      .meta(PhMeta::EditorVisibleEquals, PhMidiControlKind::Controller)
      .meta(PhMeta::Description, "Which controller, 0 to 127.")
      .property("minimum", &PhMidiControlNode::minimum,
                &PhMidiControlNode::setMinimum)
      .meta(PhMeta::Description, "The value at the low end.")
      .property("maximum", &PhMidiControlNode::maximum,
                &PhMidiControlNode::setMaximum)
      .meta(PhMeta::Description, "The value at the high end.")
      .property("initial", &PhMidiControlNode::initial,
                &PhMidiControlNode::setInitial)
      .meta(PhMeta::Description,
            "The value until it is first moved: MIDI does not say where a "
            "knob is.");

  PhType<PhMidiNoteNode>("MidiNoteNode")
      .module("MIDI")
      .constructor<>()
      .base<PhMidiListenNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "MIDI Note")
      .property("note", &PhMidiNoteNode::note, &PhMidiNoteNode::setNote)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description,
            "Which note, 0 to 127; 60 is middle C. -1 is any, one a step.");

  PhType<PhMidiSendNode>("MidiSendNode")
      .module("MIDI")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "MIDI Send")
      .property("device", &PhMidiSendNode::device, &PhMidiSendNode::setDevice)
      .meta(PhMeta::Description, "The MIDI Device asset to play.")
      .property("kind", &PhMidiSendNode::kind, &PhMidiSendNode::setKind)
      .property("channel", &PhMidiSendNode::channel,
                &PhMidiSendNode::setChannel)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .property("number", &PhMidiSendNode::number, &PhMidiSendNode::setNumber)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .meta(PhMeta::Description,
            "Which note, controller or program. The input of the same name "
            "takes its place.");
}
