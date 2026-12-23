#include "graph/nodes/music/PhNoteBridgeNodes.hpp"

#include "audio/PhMusicalText.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioNotes.hpp"
#include "graph/PhChannels.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <limits>
#include <vector>

namespace {

class PlayProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const PhAudioEventLog> _log;
  uint64_t _place;
  PhAudioEventQueue _ends;
  int _sampleRate = 48000;

public:
  explicit PlayProcessor(std::shared_ptr<const PhAudioEventLog> log)
      : _log(std::move(log)), _place(_log->end()) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<PlayProcessor *>(&previous)) {
      _place = from->_place;
      _ends = from->_ends;
    }
  }
  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    if (!out)
      return;
    const PhAudioTransport &now = block.transport;
    PhAudioEvent event;
    int64_t frame = 0;
    while (_log->read(_place, event, frame)) {
      out->add(event);
      PhMusicalLength length;
      length.amount = phParameter(block, 0);
      length.unit = static_cast<PhMusicalLength::Unit>(
          static_cast<int>(phParameter(block, 1)));
      if (event.type != PhAudioEventType::NoteOn || length.amount <= 0.0)
        continue;
      const double frames =
          length.unit == PhMusicalLength::Unit::Seconds
              ? length.amount * _sampleRate
          : now.perFrame > 0.0
              ? length.quarters(now, _sampleRate) / now.perFrame
              : 0.0;
      event.type = PhAudioEventType::NoteOff;
      event.value = 0.0f;
      if (!_ends.add(event,
                     now.frame + std::max<int64_t>(1, std::llround(frames)))) {
        event.offset = block.frames - 1;
        out->add(event);
      }
    }
    _ends.run(now.frame, block.frames, *out);
  }
};

class TriggerProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<PhAudioEventLog> _log;

public:
  explicit TriggerProcessor(std::shared_ptr<PhAudioEventLog> log)
      : _log(std::move(log)) {}

  void process(const PhAudioProcessBlock &block) override {
    const auto wanted = static_cast<int>(phParameter(block, 0));
    for (const PhAudioEvent &event : block.eventsIn()) {
      const bool isNote = event.type == PhAudioEventType::NoteOn ||
                          event.type == PhAudioEventType::NoteOff;
      if (event.type == PhAudioEventType::Silence ||
          (isNote && (wanted < 0 || event.number == wanted)))
        _log->add(event, block.transport.frame + event.offset);
    }
  }
};

// Each chord as its notes and then a Silence, which says that it is whole.
class ChordProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<PhAudioEventLog> _log;
  std::array<PhAudioEvent, 64> _notes;
  size_t _count = 0;
  int64_t _first = 0;
  int _sampleRate = 48000;

  void finish(size_t least) {
    if (_count >= least) {
      for (size_t i = 0; i < _count; ++i)
        _log->add(_notes[i], _first);
      PhAudioEvent end;
      end.type = PhAudioEventType::Silence;
      _log->add(end, _first);
    }
    _count = 0;
  }

public:
  explicit ChordProcessor(std::shared_ptr<PhAudioEventLog> log)
      : _log(std::move(log)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<ChordProcessor *>(&previous)) {
      _notes = from->_notes;
      _count = from->_count;
      _first = from->_first;
    }
  }
  void process(const PhAudioProcessBlock &block) override {
    const auto window = static_cast<int64_t>(
        static_cast<double>(phParameter(block, 0)) * _sampleRate);
    const auto least =
        static_cast<size_t>(std::max(1.0f, phParameter(block, 1)));
    const int64_t begin = block.transport.frame;
    for (const PhAudioEvent &event : block.eventsIn()) {
      if (event.type != PhAudioEventType::NoteOn)
        continue;
      const int64_t at = begin + event.offset;
      if (_count > 0 && at - _first > window)
        finish(least);
      if (_count == 0)
        _first = at;
      if (_count < _notes.size())
        _notes[_count++] = event;
    }
    if (_count > 0 && begin + block.frames - _first > window)
      finish(least);
  }
};

// Where a number of the graph is; none before it is anywhere.
struct Knob {
  static constexpr float kNowhere = std::numeric_limits<float>::quiet_NaN();
  std::atomic<float> value{kNowhere};
};

class KnobProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const Knob> _knob;
  PhAudioEvent _said; // the last; of no number while there is none

public:
  explicit KnobProcessor(std::shared_ptr<const Knob> knob)
      : _knob(std::move(knob)) {
    _said.value = Knob::kNowhere;
  }

  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<KnobProcessor *>(&previous))
      _said = from->_said;
  }
  void process(const PhAudioProcessBlock &block) override {
    PhAudioEventList *out = block.eventsOut();
    const float value = _knob->value.load(std::memory_order_relaxed);
    if (!out || std::isnan(value))
      return;
    PhAudioEvent event;
    switch (
        static_cast<PhPlayedControl>(static_cast<int>(phParameter(block, 0)))) {
    case PhPlayedControl::Controller:
      event.type = PhAudioEventType::Control;
      break;
    case PhPlayedControl::Pressure:
      event.type = PhAudioEventType::Pressure;
      break;
    case PhPlayedControl::PitchBend:
      event.type = PhAudioEventType::PitchBend;
      break;
    }
    event.number = event.type == PhAudioEventType::Control
                       ? static_cast<int16_t>(phParameter(block, 1))
                       : int16_t{0};
    event.channel = static_cast<int16_t>(phParameter(block, 2));
    event.value = std::clamp(
        value, event.type == PhAudioEventType::PitchBend ? -1.0f : 0.0f, 1.0f);
    if (event.type == _said.type && event.number == _said.number &&
        event.channel == _said.channel && event.value == _said.value)
      return;
    _said = event;
    out->add(event);
  }
};

class VoiceProcessor : public PhAudioProcessor {
private:
  struct Held {
    uint32_t note = 0;
    int number = 0;
    float velocity = 0.0f;
    size_t channel = 0;
  };
  std::array<Held, 32> _held;
  size_t _count = 0;
  double _pitch = 60.0; // on its way to that of the last note
  double _target = 60.0;
  double _step = 0.0;
  float _velocity = 0.0f;
  // Of each channel: an instrument that bends each note by itself gives it one
  // of its own.
  std::array<double, 17> _bends{};
  size_t _channel = 0;
  bool _began = false; // whether a note has ever been played
  bool _open = false;  // the gate, a sample ago
  bool _breathes = false;
  int _sampleRate = 48000;

  void goTo(const Held &held, bool glides, float seconds) {
    _target = held.number;
    _velocity = held.velocity;
    _channel = held.channel;
    const double frames = static_cast<double>(seconds) * _sampleRate;
    _step = glides && frames >= 1.0 ? (_target - _pitch) / frames : 0.0;
    if (_step == 0.0)
      _pitch = _target;
  }

  void take(const PhAudioEvent &event, float glide, bool legato) {
    const auto channel =
        static_cast<size_t>(std::clamp<int>(event.channel, 0, 16));
    const auto end = _held.begin() + static_cast<std::ptrdiff_t>(_count);
    switch (event.type) {
    case PhAudioEventType::NoteOn:
      if (_count == _held.size()) { // the one held longest is forgotten
        std::copy(_held.begin() + 1, _held.end(), _held.begin());
        --_count;
      }
      // Also when the last one ends as this one begins.
      _breathes = _open && !legato;
      _held[_count++] = {event.note, event.number, event.value, channel};
      goTo(_held[_count - 1], _began, glide);
      _began = true;
      break;
    case PhAudioEventType::NoteOff: {
      const bool wasLast = _count > 0 && _held[_count - 1].note == event.note;
      _count = static_cast<size_t>(
          std::remove_if(_held.begin(), end,
                         [&](const Held &h) { return h.note == event.note; }) -
          _held.begin());
      if (wasLast && _count > 0)
        goTo(_held[_count - 1], true, glide);
      break;
    }
    case PhAudioEventType::Silence:
      _count = 0;
      break;
    case PhAudioEventType::PitchBend:
      _bends[channel] = event.value;
      break;
    default:
      break;
    }
  }

public:
  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(1, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    if (const auto *from = dynamic_cast<VoiceProcessor *>(&previous))
      *this = *from;
  }

  void process(const PhAudioProcessBlock &block) override {
    if (block.outputChannels < 3)
      return;
    const float glide = phParameter(block, 0);
    const bool legato = phParameter(block, 1) != 0.0f;
    const double range = phParameter(block, 2);
    const double tuning = phParameter(block, 3);
    const PhAudioEventList &events = block.eventsIn();
    size_t next = 0;
    double said = -1.0;
    float hertz = 0.0f;
    for (int f = 0; f < block.frames; ++f) {
      while (next < events.size() && events[next].offset <= f)
        take(events[next++], glide, legato);
      if (_pitch != _target) {
        _pitch += _step;
        if ((_step > 0.0) == (_pitch >= _target))
          _pitch = _target;
      }
      if (const double pitch = _pitch + _bends[_channel] * range;
          pitch != said) {
        said = pitch;
        hertz = static_cast<float>(tuning * std::exp2((pitch - 69.0) / 12.0));
      }
      block.output[0][f] = _began ? hertz : 0.0f;
      // Closed for a sample between two notes, for an envelope to begin again.
      _open = _count > 0 && !_breathes;
      block.output[1][f] = _open ? 1.0f : 0.0f;
      block.output[2][f] = _velocity;
      _breathes = false;
    }
  }
};

} // namespace

struct PhPlayNoteNode::Impl {
  std::shared_ptr<PhAudioEventLog> log = std::make_shared<PhAudioEventLog>();
  int note = 60;
  float velocity = 0.8f;
  int channel = 1;
  std::string length = "1/8";
  uint64_t seenPlay = 0;
  uint64_t seenRelease = 0;
  std::deque<PhAudioEvent> on; // those that wait for a release

  void release() {
    for (PhAudioEvent &event : on) {
      event.type = PhAudioEventType::NoteOff;
      event.value = 0.0f;
      log->add(event, 0);
    }
    on.clear();
  }
};

PhPlayNoteNode::PhPlayNoteNode()
    : PhSignalSettingsNode("Play Note", {0.5f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("play");
  addExecInput("release");
  addEventOutput("notes");
}

PhPlayNoteNode::~PhPlayNoteNode() = default;

int PhPlayNoteNode::note() const { return _impl->note; }
void PhPlayNoteNode::setNote(int note) {
  note = std::clamp(note, 0, 127);
  if (_impl->note == note)
    return;
  _impl->note = note;
  notifyPropertyChanged("note");
}

float PhPlayNoteNode::velocity() const { return _impl->velocity; }
void PhPlayNoteNode::setVelocity(float velocity) {
  velocity = std::isfinite(velocity) ? std::clamp(velocity, 0.0f, 1.0f) : 0.0f;
  if (_impl->velocity == velocity)
    return;
  _impl->velocity = velocity;
  notifyPropertyChanged("velocity");
}

int PhPlayNoteNode::channel() const { return _impl->channel; }
void PhPlayNoteNode::setChannel(int channel) {
  channel = std::clamp(channel, 1, 16);
  if (_impl->channel == channel)
    return;
  _impl->channel = channel;
  notifyPropertyChanged("channel");
}

const std::string &PhPlayNoteNode::length() const { return _impl->length; }
void PhPlayNoteNode::setLength(const std::string &length) {
  if (_impl->length == length)
    return;
  _impl->length = length;
  if (length.empty()) {
    setSetting(0, 0.0f, 0.0f, 0.0f, "length");
  } else if (const auto read = PhMusicalLength::parse(length)) {
    setSetting(0, static_cast<float>(read->amount), 1e-3f, 1e4f, "length");
    setSetting(1, static_cast<float>(read->unit), 0.0f, 2.0f, "length");
  }
  notifyPropertyChanged("length");
}
std::string PhPlayNoteNode::lengthOptions() const {
  return "\tuntil released\n" + PhMusicalLength::options();
}

void PhPlayNoteNode::onStart() {
  _impl->seenPlay = findInput("play")->revision();
  _impl->seenRelease = findInput("release")->revision();
  _impl->on.clear();
}

void PhPlayNoteNode::onStop() { _impl->release(); }

void PhPlayNoteNode::process() {
  if (const uint64_t revision = findInput("release")->revision();
      revision != _impl->seenRelease) {
    _impl->seenRelease = revision;
    _impl->release();
  }
  const uint64_t revision = findInput("play")->revision();
  if (revision == _impl->seenPlay)
    return;
  _impl->seenPlay = revision;
  PhAudioEvent event;
  event.channel = static_cast<int16_t>(_impl->channel);
  event.number = static_cast<int16_t>(_impl->note);
  event.note = phNextNote();
  event.value = _impl->velocity;
  _impl->log->add(event, 0);
  if (_impl->length.empty())
    _impl->on.push_back(event);
}

std::unique_ptr<PhAudioProcessor>
PhPlayNoteNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<PlayProcessor>(_impl->log);
}

struct PhNotesToTriggerNode::Impl {
  std::shared_ptr<PhAudioEventLog> log = std::make_shared<PhAudioEventLog>();
  uint64_t place = 0;
  int on = 0;
  uint64_t pressed = 0;
  uint64_t released = 0;
};

PhNotesToTriggerNode::PhNotesToTriggerNode()
    : PhSignalSettingsNode("Notes to Trigger", {-1.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addEventInput("notes");
  addExecOutput("pressed");
  addExecOutput("released");
  addOutput("number", "number");
  addOutput("velocity", "number");
  addOutput("on", "bool");
}

PhNotesToTriggerNode::~PhNotesToTriggerNode() = default;

void PhNotesToTriggerNode::onStart() {
  _impl->place = _impl->log->end();
  _impl->on = 0;
}

void PhNotesToTriggerNode::process() {
  PhAudioEvent event;
  int64_t frame = 0;
  if (_impl->log->read(_impl->place, event, frame)) {
    if (event.type == PhAudioEventType::NoteOn) {
      ++_impl->on;
      findOutput("number")->setValue(static_cast<double>(event.number));
      findOutput("velocity")->setValue(static_cast<double>(event.value));
      findOutput("pressed")->setValue(++_impl->pressed);
    } else if (_impl->on > 0) {
      _impl->on = event.type == PhAudioEventType::Silence ? 0 : _impl->on - 1;
      if (event.type == PhAudioEventType::NoteOff)
        findOutput("number")->setValue(static_cast<double>(event.number));
      findOutput("released")->setValue(++_impl->released);
    }
  }
  findOutput("on")->setValue(_impl->on > 0);
}

std::unique_ptr<PhAudioProcessor>
PhNotesToTriggerNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<TriggerProcessor>(_impl->log);
}

struct PhNotesToChordNode::Impl {
  std::shared_ptr<PhAudioEventLog> log = std::make_shared<PhAudioEventLog>();
  uint64_t place = 0;
  std::vector<PhAudioEvent> notes; // of the one that is being read
  uint64_t played = 0;
};

PhNotesToChordNode::PhNotesToChordNode()
    : PhSignalSettingsNode("Notes to Chord", {0.05f, 2.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addEventInput("notes");
  addExecOutput("played");
  addOutput("numbers", "channels");
  addOutput("velocities", "channels");
  addOutput("count", "number");
}

PhNotesToChordNode::~PhNotesToChordNode() = default;

void PhNotesToChordNode::onStart() {
  _impl->place = _impl->log->end();
  _impl->notes.clear();
}

void PhNotesToChordNode::process() {
  PhAudioEvent event;
  int64_t frame = 0;
  std::vector<PhAudioEvent> &notes = _impl->notes;
  // One a step, as Notes to Trigger gives its notes.
  while (_impl->log->read(_impl->place, event, frame)) {
    if (event.type == PhAudioEventType::NoteOn) {
      notes.push_back(event);
      continue;
    }
    if (notes.empty())
      continue;
    std::ranges::stable_sort(notes, {}, &PhAudioEvent::number);
    std::vector<double> numbers;
    std::vector<double> velocities;
    for (const PhAudioEvent &note : notes) {
      numbers.push_back(note.number);
      velocities.push_back(static_cast<double>(note.value));
    }
    notes.clear();
    const auto names = PhChannels::numbered(numbers.size());
    findOutput("count")->setValue(static_cast<double>(numbers.size()));
    findOutput("numbers")->setValue(
        PhVariant(std::make_shared<PhChannels>(names, std::move(numbers))));
    findOutput("velocities")
        ->setValue(PhVariant(
            std::make_shared<PhChannels>(names, std::move(velocities))));
    findOutput("played")->setValue(++_impl->played);
    return;
  }
}

std::unique_ptr<PhAudioProcessor>
PhNotesToChordNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<ChordProcessor>(_impl->log);
}

struct PhControlToNotesNode::Impl {
  std::shared_ptr<Knob> knob = std::make_shared<Knob>();
};

PhControlToNotesNode::PhControlToNotesNode()
    : PhSignalSettingsNode("Control to Notes", {0.0f, 1.0f, 1.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("value", "number");
  addEventOutput("notes");
}

PhControlToNotesNode::~PhControlToNotesNode() = default;

PhPlayedControl PhControlToNotesNode::control() const {
  return static_cast<PhPlayedControl>(static_cast<int>(setting(0)));
}
void PhControlToNotesNode::setControl(PhPlayedControl control) {
  setSetting(0, static_cast<float>(control), 0.0f, 2.0f, "control");
}

void PhControlToNotesNode::onStart() {
  _impl->knob->value.store(Knob::kNowhere);
}

void PhControlToNotesNode::process() {
  const PhVariant &value = findInput("value")->value();
  if (!value.isValid() || value.isNull())
    return;
  if (const auto number = static_cast<float>(value.toReal());
      std::isfinite(number))
    _impl->knob->value.store(number, std::memory_order_relaxed);
}

std::unique_ptr<PhAudioProcessor>
PhControlToNotesNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<KnobProcessor>(_impl->knob);
}

PhNotesToSignalNode::PhNotesToSignalNode()
    : PhSignalSettingsNode("Notes to Signal", {0.0f, 0.0f, 2.0f, 440.0f}) {
  addEventInput("notes");
  addSignalOutput("frequency");
  addSignalOutput("gate");
  addSignalOutput("velocity");
}

int PhNotesToSignalNode::outputPortChannels(int, std::span<const int>,
                                            int) const {
  return 1;
}

std::unique_ptr<PhAudioProcessor>
PhNotesToSignalNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<VoiceProcessor>();
}

PH_REGISTRATION {
  PhType<PhPlayNoteNode>("PlayNoteNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description, "A note, played by a pulse of the graph.")
      .method("lengthOptions", &PhPlayNoteNode::lengthOptions)
      .property("note", &PhPlayNoteNode::note, &PhPlayNoteNode::setNote)
      .meta(PhMeta::Description, "Which key; 60 is middle C.")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .property("velocity", &PhPlayNoteNode::velocity,
                &PhPlayNoteNode::setVelocity)
      .meta(PhMeta::Description, "How hard.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("channel", &PhPlayNoteNode::channel,
                &PhPlayNoteNode::setChannel)
      .meta(PhMeta::Description, "The channel an instrument hears it on.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16)
      .property("length", &PhPlayNoteNode::length, &PhPlayNoteNode::setLength)
      .meta(PhMeta::OptionsMethod, "lengthOptions")
      .meta(PhMeta::Description,
            "How long: 1/8, 1 bar, 100 ms. Empty holds it until release.");

  PhType<PhNotesToTriggerNode>("NotesToTriggerNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Notes as pulses of the graph: one press or release a step, "
                "in the order they were played.")
      .property("note", &PhNotesToTriggerNode::note,
                &PhNotesToTriggerNode::setNote)
      .meta(PhMeta::Description, "Only this key; -1 is any.")
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Max, 127);

  PhType<PhNotesToChordNode>("NotesToChordNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "Notes that are played together, as one: a pulse for the "
                "whole chord, and its notes from the lowest up.")
      .property("window", &PhNotesToChordNode::window,
                &PhNotesToChordNode::setWindow)
      .meta(PhMeta::Description,
            "How long after the first note the others may come. The chord is "
            "given when that is over.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Step, 0.01)
      .property("atLeast", &PhNotesToChordNode::atLeast,
                &PhNotesToChordNode::setAtLeast)
      .meta(PhMeta::Description,
            "How many notes there have to be. Fewer are passed over.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 64);

  PhType<PhControlToNotesNode>("ControlToNotesNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "A number of the graph as a knob, a pressure or the pitch "
                "wheel, for what plays the notes: wire it to the same pin as "
                "they are.")
      .property("control", &PhControlToNotesNode::control,
                &PhControlToNotesNode::setControl)
      .meta(PhMeta::Description,
            "What is moved: a knob or a pressure from 0 to 1, and the wheel "
            "from -1 to 1.")
      .property("number", &PhControlToNotesNode::number,
                &PhControlToNotesNode::setNumber)
      .meta(PhMeta::Description, "Which controller: 1 is the mod wheel.")
      .meta(PhMeta::EditorVisibleWhen, "control")
      .meta(PhMeta::EditorVisibleEquals, PhPlayedControl::Controller)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 127)
      .property("channel", &PhControlToNotesNode::channel,
                &PhControlToNotesNode::setChannel)
      .meta(PhMeta::Description, "The channel whose notes it is for.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 16);

  PhType<PhNotesToSignalNode>("NotesToSignalNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Music")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Description,
                "The last note that is held, as signals: its frequency for an "
                "Oscillator's fm, a gate for an Envelope, and its velocity.")
      .property("glide", &PhNotesToSignalNode::glide,
                &PhNotesToSignalNode::setGlide)
      .meta(PhMeta::Description, "How long it takes from one note to another.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 10.0)
      .meta(PhMeta::Step, 0.01)
      .property("legato", &PhNotesToSignalNode::legato,
                &PhNotesToSignalNode::setLegato)
      .meta(PhMeta::Description,
            "Notes played while another is held do not begin the envelope "
            "again.")
      .property("bendRange", &PhNotesToSignalNode::bendRange,
                &PhNotesToSignalNode::setBendRange)
      .meta(PhMeta::Description,
            "How many semitones the pitch wheel is, each way.")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 96.0)
      .property("tuning", &PhNotesToSignalNode::tuning,
                &PhNotesToSignalNode::setTuning)
      .meta(PhMeta::Description, "What A4 is.")
      .meta(PhMeta::Unit, "Hz")
      .meta(PhMeta::Min, 100.0)
      .meta(PhMeta::Max, 1000.0);
}
