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
constexpr int kMostNumber = 16383; // of a parameter

// What carries a parameter's number and value, and is no knob.
bool isPartOfAParameter(const PhMidiMessage &message) {
  return message.type == PhMidiType::Control && message.number >= 98 &&
         message.number <= 101;
}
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
  case PhMidiControlKind::KeyPressure:
    return PhMidiType::PolyPressure;
  case PhMidiControlKind::FineController:
    return PhMidiType::Control14;
  case PhMidiControlKind::Registered:
    return PhMidiType::Registered;
  case PhMidiControlKind::NonRegistered:
    return PhMidiType::NonRegistered;
  default:
    return PhMidiType::Control;
  }
}

void PhMidiControlNode::setKind(PhMidiControlKind kind) {
  if (_kind == kind)
    return;
  _kind = kind;
  _last.reset();
  notifyPropertyChanged("kind");
}

void PhMidiControlNode::setNumber(int number) {
  number = std::clamp(number, 0, kMostNumber);
  if (_number == number)
    return;
  _number = number;
  _last.reset();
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

void PhMidiControlNode::onStart() {
  PhMidiListenNode::onStart();
  _last.reset();
}

void PhMidiControlNode::process() {
  bool changed = false;
  for (const PhMidiMessage &m : take()) {
    if (learn()) {
      if (isPartOfAParameter(m))
        continue; // the parameter itself comes with its value
      if (m.type == PhMidiType::Control)
        setKind(PhMidiControlKind::Controller);
      else if (m.type == PhMidiType::Registered)
        setKind(PhMidiControlKind::Registered);
      else if (m.type == PhMidiType::NonRegistered)
        setKind(PhMidiControlKind::NonRegistered);
      else if (m.type == PhMidiType::PitchBend)
        setKind(PhMidiControlKind::PitchBend);
      else if (m.type == PhMidiType::ChannelPressure)
        setKind(PhMidiControlKind::Pressure);
      else
        continue; // a key is no knob
      if (m.type != PhMidiType::PitchBend &&
          m.type != PhMidiType::ChannelPressure)
        setNumber(m.number);
      setChannel(m.channel);
      setLearn(false);
    }
    if (m.type == type() && isChannel(m) &&
        (m.type == PhMidiType::PitchBend ||
         m.type == PhMidiType::ChannelPressure || m.number == _number)) {
      _last = m.level();
      changed = true;
    }
  }
  // The device's memory rather than the message's value: it also knows where
  // the knob was left before this node was there. A take that is played has no
  // such memory.
  const auto *midi = dynamic_cast<const PhMidiDeviceResource *>(device().get());
  const auto level = midi ? midi->heard(type(), channel(), _number) : _last;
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
  number = std::clamp(number, 0, kMostNumber);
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
    m.number = static_cast<int>(std::lround(
        std::clamp(number.toReal(), 0.0, static_cast<double>(kMostNumber))));
  // A parameter has more of them than a key or a knob.
  if (_kind == PhMidiSendKind::FineController)
    m.number = std::min(m.number, 31);
  else if (_kind != PhMidiSendKind::Registered &&
           _kind != PhMidiSendKind::NonRegistered)
    m.number = std::min(m.number, 127);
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
  case PhMidiSendKind::Pressure:
    m.type = PhMidiType::ChannelPressure;
    m.number = 0;
    m.value = PhMidiMessage::valueOf(m.type, level);
    break;
  case PhMidiSendKind::KeyPressure:
  case PhMidiSendKind::FineController:
  case PhMidiSendKind::Registered:
  case PhMidiSendKind::NonRegistered:
    m.type = _kind == PhMidiSendKind::KeyPressure ? PhMidiType::PolyPressure
             : _kind == PhMidiSendKind::FineController ? PhMidiType::Control14
             : _kind == PhMidiSendKind::Registered ? PhMidiType::Registered
                                                   : PhMidiType::NonRegistered;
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

// ── System exclusive ───────────────────────────────────────────────────────

struct PhMidiExclusiveNode::Impl {
  std::string match;
  std::string message;
  std::deque<std::string> waiting;
  int64_t startNs = 0;
  uint64_t seenSend = 0;
};

PhMidiExclusiveNode::PhMidiExclusiveNode()
    : PhSensorNode(PhMidiBytesSensor::kKind), _impl(std::make_unique<Impl>()) {
  setName("MIDI SysEx");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("send");
  addInput("message", "string");
  addOutput("bytes", "string");
  addOutput("sent", "bool");
  addExecOutput("received");
}

PhMidiExclusiveNode::~PhMidiExclusiveNode() = default;

const std::string &PhMidiExclusiveNode::match() const { return _impl->match; }
void PhMidiExclusiveNode::setMatch(const std::string &match) {
  if (_impl->match == match)
    return;
  _impl->match = match;
  notifyPropertyChanged("match");
}

const std::string &PhMidiExclusiveNode::message() const {
  return _impl->message;
}
void PhMidiExclusiveNode::setMessage(const std::string &message) {
  if (_impl->message == message)
    return;
  _impl->message = message;
  notifyPropertyChanged("message");
}

void PhMidiExclusiveNode::onStart() {
  PhSensorNode::onStart();
  _impl->startNs = PhHostClock::now();
  _impl->seenSend = findInput("send")->revision();
  _impl->waiting.clear();
}

void PhMidiExclusiveNode::process() {
  if (const auto sensor = current<PhMidiBytesSensor>(); takeNew(sensor)) {
    const auto begin = phMidiFromHex(_impl->match);
    for (const auto &frame : sensor->since(lastTaken()))
      if (frame->stamp.hostTimeNs >= _impl->startNs && begin &&
          begin->size() <= frame->bytes.size() &&
          std::equal(begin->begin(), begin->end(), frame->bytes.begin()))
        _impl->waiting.push_back(phMidiHex(frame->bytes));
  }
  while (_impl->waiting.size() > kMostWaiting)
    _impl->waiting.pop_front();
  if (!_impl->waiting.empty()) {
    findOutput("bytes")->setValue(PhVariant(_impl->waiting.front()));
    _impl->waiting.pop_front();
    trigger("received");
  }

  const uint64_t pulse = findInput("send")->revision();
  if (pulse == _impl->seenSend)
    return;
  _impl->seenSend = pulse;
  const PhVariant wired = findInput("message")->value();
  auto *midi = dynamic_cast<PhMidiDeviceResource *>(device().get());
  findOutput("sent")->setValue(
      midi &&
      midi->sendBytes(wired.isValid() ? wired.toString() : _impl->message));
}

// ── Timecode ───────────────────────────────────────────────────────────────

struct PhMidiTimecodeNode::Impl {
  PhRef<PhMidiDeviceResource> device;
  PhTimecodeRate rate = PhTimecodeRate::Fps_30;
  PhTimecode last;
  bool runs = false;

  void stop() {
    if (auto *to = device.get(); to && runs)
      to->sendTimecode(last, false, PhHostClock::now());
    runs = false;
  }
};

PhMidiTimecodeNode::PhMidiTimecodeNode() : _impl(std::make_unique<Impl>()) {
  setName("MIDI Timecode");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("timecode", "string");
  addInput("running", "bool");
}

PhMidiTimecodeNode::~PhMidiTimecodeNode() = default;

PhRef<PhMidiDeviceResource> PhMidiTimecodeNode::device() const {
  return _impl->device;
}
void PhMidiTimecodeNode::setDevice(PhRef<PhMidiDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->stop();
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

PhTimecodeRate PhMidiTimecodeNode::rate() const { return _impl->rate; }
void PhMidiTimecodeNode::setRate(PhTimecodeRate rate) {
  if (_impl->rate == rate)
    return;
  _impl->rate = rate;
  notifyPropertyChanged("rate");
}

void PhMidiTimecodeNode::onStop() { _impl->stop(); }

void PhMidiTimecodeNode::process() {
  auto *to = _impl->device.get();
  const PhVariant text = findInput("timecode")->value();
  if (!to || !text.isValid())
    return;
  const PhTimecode label =
      PhTimecode::fromString(text.toString(), phTimecodeFrameRate(_impl->rate),
                             phTimecodeDropFrame(_impl->rate));
  if (!label.isValid())
    return;
  // Nothing said of whether it runs, it does while it changes.
  const PhVariant said = findInput("running")->value();
  _impl->runs = said.isValid() ? said.toBool() : label != _impl->last;
  _impl->last = label;
  to->sendTimecode(label, _impl->runs, PhHostClock::now());
}

PH_REGISTRATION {
  PhEnum<PhMidiControlKind>("MidiControlKind")
      .module("MIDI")
      .value("Controller", PhMidiControlKind::Controller)
      .value("PitchBend", PhMidiControlKind::PitchBend)
      .value("Pressure", PhMidiControlKind::Pressure)
      .value("KeyPressure", PhMidiControlKind::KeyPressure)
      .value("FineController", PhMidiControlKind::FineController)
      .value("Registered", PhMidiControlKind::Registered)
      .value("NonRegistered", PhMidiControlKind::NonRegistered);
  PhEnum<PhMidiSendKind>("MidiSendKind")
      .module("MIDI")
      .value("Note", PhMidiSendKind::Note)
      .value("Controller", PhMidiSendKind::Controller)
      .value("PitchBend", PhMidiSendKind::PitchBend)
      .value("Program", PhMidiSendKind::Program)
      .value("Pressure", PhMidiSendKind::Pressure)
      .value("KeyPressure", PhMidiSendKind::KeyPressure)
      .value("FineController", PhMidiSendKind::FineController)
      .value("Registered", PhMidiSendKind::Registered)
      .value("NonRegistered", PhMidiSendKind::NonRegistered);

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
            "how hard the keys, or one of them, are pressed. A fine "
            "controller is two, of 16384 steps; Registered and NonRegistered "
            "are the parameters a manual lists as RPN and NRPN.")
      .property("number", &PhMidiControlNode::number,
                &PhMidiControlNode::setNumber)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostNumber)
      .meta(PhMeta::Description,
            "Which controller, 0 to 127; a fine one, 0 to 31; a parameter, 0 "
            "to 16383 (its two numbers as one: the first times 128, and the "
            "second). The pitch wheel and the pressure have none.")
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
      .meta(PhMeta::Max, kMostNumber)
      .meta(PhMeta::Description,
            "Which note, controller, program or parameter. The input of the "
            "same name takes its place.");

  PhType<PhMidiExclusiveNode>("MidiExclusiveNode")
      .module("MIDI")
      .constructor<>()
      .base<PhSensorNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "MIDI SysEx")
      .typeMeta(PhMeta::Description,
                "System exclusive messages, heard and sent, as hexadecimal.")
      .property("match", &PhMidiExclusiveNode::match,
                &PhMidiExclusiveNode::setMatch)
      .meta(PhMeta::Description,
            "Only messages that begin so, such as F0 7E. Empty is any.")
      .property("message", &PhMidiExclusiveNode::message,
                &PhMidiExclusiveNode::setMessage)
      .meta(PhMeta::Description,
            "What \"send\" sends, from F0 to F7: F0 7E 7F 06 01 F7 asks an "
            "instrument who it is.");

  PhType<PhMidiTimecodeNode>("MidiTimecodeNode")
      .module("MIDI")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "MIDI Timecode")
      .typeMeta(PhMeta::Description,
                "Sends a timecode, such as a Timecode Generator's, as MIDI "
                "timecode.")
      .property("device", &PhMidiTimecodeNode::device,
                &PhMidiTimecodeNode::setDevice)
      .meta(PhMeta::Description, "The MIDI Device asset to send it on.")
      .property("rate", &PhMidiTimecodeNode::rate, &PhMidiTimecodeNode::setRate)
      .meta(PhMeta::Description,
            "The frame rate of the timecode. 23.976 is sent as 24, which is "
            "all that MIDI knows.");
}
