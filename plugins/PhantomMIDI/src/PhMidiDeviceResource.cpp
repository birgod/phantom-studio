#include "PhMidiDeviceResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhArrivalClock.hpp>
#include <core/PhHostClock.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMidiPorts.hpp"
#include "PhMidiTimecode.hpp"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <deque>
#include <format>
#include <limits>
#include <mutex>
#include <set>
#include <utility>

namespace {

using Clock = PhDeviceResource::Clock;

// Several seconds of a busy keyboard, for a graph that was held up.
constexpr size_t kHistory = 1024;
constexpr size_t kTimecodeHistory = 64;
// Without a piece for this long the code has stopped.
constexpr int64_t kFreewheelNs = 500'000'000;
// Short: a port that is gone and back between two looks seems never to have
// left, but is no longer connected.
constexpr auto kLookAgain = std::chrono::milliseconds(250);
constexpr size_t kMostQueued = 4096;

using Key = std::pair<int, int>; // channel, note

std::string joined(const std::vector<std::string> &names) {
  std::string text;
  for (const auto &name : names)
    text += (text.empty() ? "" : "\n") + name;
  return text;
}

} // namespace

struct PhMidiDeviceResource::Impl {
  mutable std::mutex mutex;
  std::string input;
  std::string output;
  std::shared_ptr<PhMidiPorts> ports = PhMidiPorts::ofSystem();

  std::shared_ptr<PhMidiSensor> midi =
      std::make_shared<PhMidiSensor>("Midi", kHistory);
  std::shared_ptr<PhTimecodeSensor> timecodes =
      std::make_shared<PhTimecodeSensor>("Timecode", kTimecodeHistory);

  // ── Heard ───────────────────────────────────────────────────────────────
  // By channel, 0 being the latest of any.
  struct Heard {
    std::array<std::optional<float>, 128> controls;
    std::optional<float> pressure;
    std::optional<float> bend;
  };
  std::array<Heard, 17> heard;
  std::set<Key> down;
  std::string lastMessage;
  uint64_t sequence = 0;

  // The timecode.
  PhMidiTimecodeReader reader;
  PhArrivalClock clock;
  PhTimecodeFrame last;
  uint64_t timecodeSequence = 0;
  int64_t lastPieceNs = 0;
  std::string timecode;

  // ── To play ─────────────────────────────────────────────────────────────
  std::condition_variable wake;
  bool playing = false; // an output is open
  std::deque<PhMidiMessage> queue;

  // On the port's thread.
  void receive(const uint8_t *bytes, size_t size) {
    const int64_t now = PhHostClock::now();
    std::lock_guard lock(mutex);
    if (size >= 2 && bytes[0] == 0xF1) {
      const int64_t at = clock.note(now);
      lastPieceNs = now;
      if (const auto reading = reader.quarterFrame(bytes[1], at))
        tell(reading->timecode, reading->timeNs, reading->reversed ? -1 : 1);
      return;
    }
    if (const auto label = PhMidiTimecodeReader::fullFrame(bytes, size)) {
      // A locate: it stands there until pieces come.
      reader.reset();
      clock.reset();
      tell(*label, now, 0);
      return;
    }
    if (const auto message = phMidiParse(bytes, size))
      take(*message, now);
  }

  void take(const PhMidiMessage &message, int64_t now) {
    const auto keep = [&](auto &&where) {
      where(heard[0]) = message.level();
      where(heard[static_cast<size_t>(message.channel)]) = message.level();
    };
    switch (message.type) {
    case PhMidiType::Control:
      keep([&](Heard &h) -> auto & {
        return h.controls[static_cast<size_t>(message.number)];
      });
      break;
    case PhMidiType::ChannelPressure:
      keep([](Heard &h) -> auto & { return h.pressure; });
      break;
    case PhMidiType::PitchBend:
      keep([](Heard &h) -> auto & { return h.bend; });
      break;
    case PhMidiType::NoteOn:
      down.insert({message.channel, message.number});
      break;
    case PhMidiType::NoteOff:
      down.erase({message.channel, message.number});
      break;
    default:
      break;
    }
    lastMessage = message.toString();
    PhMidiFrame frame;
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = now;
    frame.message = message;
    midi->publish(std::move(frame));
  }

  void tell(const PhTimecode &label, int64_t at, int speed) {
    PhTimecodeFrame frame;
    frame.stamp.sequence = ++timecodeSequence;
    frame.stamp.hostTimeNs = at;
    frame.timecode = label;
    frame.speed = speed;
    frame.running = speed != 0;
    last = frame;
    timecode = label.toString();
    timecodes->publish(std::move(frame));
  }

  // Under the lock.
  void stopTimecode() {
    if (last.running)
      tell(last.timecode, PhHostClock::now(), 0);
    reader.reset();
    clock.reset();
  }
};

namespace {

class MidiDriver final : public PhDeviceResource::Driver {
public:
  MidiDriver(PhMidiDeviceResource::Impl &impl, PhStatus &status,
             std::shared_ptr<PhMidiPorts> ports, std::string input,
             std::string output)
      : _impl(impl), _status(status), _ports(std::move(ports)),
        _inputName(std::move(input)), _outputName(std::move(output)) {}

  ~MidiDriver() override {
    {
      std::lock_guard lock(_impl.mutex);
      _impl.playing = false;
      _impl.wake.notify_all();
    }
    play(); // what was asked for before
    std::string why;
    for (const auto &[channel, note] : _sounding)
      _output->send(phMidiEncode({PhMidiType::NoteOff, channel, note, 0}), why);
    // Its thread takes the lock, so it goes without it.
    _input.reset();
    std::lock_guard lock(_impl.mutex);
    _impl.stopTimecode();
    for (const auto &[channel, note] : std::set<Key>(_impl.down))
      _impl.take({PhMidiType::NoteOff, channel, note, 0}, PhHostClock::now());
  }

  bool open(std::string &why) {
    if (!_inputName.empty()) {
      _input = _ports->openInput(
          _inputName,
          [impl = &_impl](const uint8_t *bytes, size_t size) {
            impl->receive(bytes, size);
          },
          why);
      if (!_input)
        return false;
    }
    if (!_outputName.empty()) {
      _output = _ports->openOutput(_outputName, why);
      if (!_output)
        return false;
      std::lock_guard lock(_impl.mutex);
      _impl.queue.clear();
      _impl.playing = true;
    }
    return true;
  }

  std::string describe() const override {
    if (_outputName.empty())
      return "Listening to " + _inputName;
    if (_inputName.empty())
      return "Playing " + _outputName;
    return std::format("Listening to {}, playing {}", _inputName, _outputName);
  }

  bool pump(std::chrono::milliseconds budget) override {
    {
      std::unique_lock lock(_impl.mutex);
      _impl.wake.wait_for(lock, budget, [&] { return !_impl.queue.empty(); });
      if (_impl.last.running &&
          PhHostClock::now() - _impl.lastPieceNs > kFreewheelNs)
        _impl.stopTimecode();
    }
    if (!play())
      return false;
    if (const auto now = Clock::now(); now >= _nextLook) {
      _nextLook = now + kLookAgain;
      if (!isThere(_inputName, true) || !isThere(_outputName, false))
        return false;
    }
    return true;
  }

private:
  bool play() {
    std::deque<PhMidiMessage> queue;
    {
      std::lock_guard lock(_impl.mutex);
      queue.swap(_impl.queue);
    }
    for (const PhMidiMessage &message : queue) {
      std::string why;
      if (!_output || !_output->send(phMidiEncode(message), why)) {
        _status.error(std::format("Cannot play {}: {}", _outputName, why));
        return false;
      }
      const Key key{message.channel, message.number};
      if (message.type == PhMidiType::NoteOn && message.value > 0)
        _sounding.insert(key);
      else if (message.type == PhMidiType::NoteOn ||
               message.type == PhMidiType::NoteOff)
        _sounding.erase(key);
    }
    return true;
  }

  // A port that is unplugged says nothing: it is no longer listed.
  bool isThere(const std::string &name, bool input) {
    if (name.empty())
      return true;
    const auto names = input ? _ports->inputs() : _ports->outputs();
    if (std::find(names.begin(), names.end(), name) != names.end())
      return true;
    _status.error(std::format("'{}' is not plugged in.", name));
    return false;
  }

  PhMidiDeviceResource::Impl &_impl;
  PhStatus &_status;
  const std::shared_ptr<PhMidiPorts> _ports;
  const std::string _inputName;
  const std::string _outputName;
  std::unique_ptr<PhMidiPorts::Input> _input;
  std::unique_ptr<PhMidiPorts::Output> _output;
  std::set<Key> _sounding; // told to play, and not yet to stop
  Clock::time_point _nextLook = Clock::now() + kLookAgain;
};

} // namespace

PhMidiDeviceResource::PhMidiDeviceResource() : _impl(std::make_shared<Impl>()) {
  setSensors({_impl->midi, _impl->timecodes});
}

PhMidiDeviceResource::~PhMidiDeviceResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhMidiDeviceResource::openDriver(std::string &why) {
  std::shared_ptr<PhMidiPorts> ports;
  std::string input;
  std::string output;
  {
    std::lock_guard lock(_impl->mutex);
    ports = _impl->ports;
    input = _impl->input;
    output = _impl->output;
  }
  if (input.empty() && output.empty()) {
    statusReporter().info("Choose the port to listen to, or to play.");
    return nullptr;
  }
  auto driver =
      std::make_unique<MidiDriver>(*_impl, statusReporter(), std::move(ports),
                                   std::move(input), std::move(output));
  if (!driver->open(why))
    return nullptr;
  return driver;
}

std::string PhMidiDeviceResource::input() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->input;
}
void PhMidiDeviceResource::setInput(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->input == name)
      return;
    _impl->input = name;
    // Another controller's knobs are other knobs.
    _impl->heard = {};
  }
  restartDriver();
  notifyPropertyChanged("input");
}

std::string PhMidiDeviceResource::output() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->output;
}
void PhMidiDeviceResource::setOutput(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->output == name)
      return;
    _impl->output = name;
  }
  restartDriver();
  notifyPropertyChanged("output");
}

void PhMidiDeviceResource::setPorts(std::shared_ptr<PhMidiPorts> ports) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->ports = std::move(ports);
  }
  restartDriver();
}

std::string PhMidiDeviceResource::inputOptions() const {
  std::shared_ptr<PhMidiPorts> ports;
  {
    std::lock_guard lock(_impl->mutex);
    ports = _impl->ports;
  }
  return joined(ports->inputs());
}

std::string PhMidiDeviceResource::outputOptions() const {
  std::shared_ptr<PhMidiPorts> ports;
  {
    std::lock_guard lock(_impl->mutex);
    ports = _impl->ports;
  }
  return joined(ports->outputs());
}

// ── Playing ────────────────────────────────────────────────────────────────

bool PhMidiDeviceResource::send(const PhMidiMessage &message) {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->playing || _impl->queue.size() >= kMostQueued)
    return false;
  _impl->queue.push_back(message);
  _impl->wake.notify_all();
  return true;
}

bool PhMidiDeviceResource::sendNote(int channel, int note, float velocity) {
  if (channel < 1 || channel > 16 || note < 0 || note > 127)
    return false;
  const int value = PhMidiMessage::valueOf(PhMidiType::NoteOn, velocity);
  return send({velocity > 0.0f ? PhMidiType::NoteOn : PhMidiType::NoteOff,
               channel, note, velocity > 0.0f ? std::max(value, 1) : 0});
}

bool PhMidiDeviceResource::sendControl(int channel, int controller,
                                       float level) {
  if (channel < 1 || channel > 16 || controller < 0 || controller > 127)
    return false;
  return send({PhMidiType::Control, channel, controller,
               PhMidiMessage::valueOf(PhMidiType::Control, level)});
}

bool PhMidiDeviceResource::sendProgram(int channel, int program) {
  if (channel < 1 || channel > 16 || program < 0 || program > 127)
    return false;
  return send({PhMidiType::Program, channel, program, 0});
}

// ── Heard ──────────────────────────────────────────────────────────────────

std::optional<float> PhMidiDeviceResource::heard(PhMidiType type, int channel,
                                                 int number) const {
  if (channel < 0 || channel > 16)
    return std::nullopt;
  std::lock_guard lock(_impl->mutex);
  const auto &h = _impl->heard[static_cast<size_t>(channel)];
  switch (type) {
  case PhMidiType::Control:
    if (number < 0 || number > 127)
      return std::nullopt;
    return h.controls[static_cast<size_t>(number)];
  case PhMidiType::ChannelPressure:
    return h.pressure;
  case PhMidiType::PitchBend:
    return h.bend;
  default:
    return std::nullopt;
  }
}

float PhMidiDeviceResource::control(int channel, int controller) const {
  return heard(PhMidiType::Control, channel, controller)
      .value_or(std::numeric_limits<float>::quiet_NaN());
}

std::string PhMidiDeviceResource::lastMessage() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lastMessage;
}

std::string PhMidiDeviceResource::timecode() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->timecode;
}

PH_REGISTRATION {
  PhType<PhMidiDeviceResource>("MidiDeviceResource")
      .module("MIDI")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "MIDI Device")
      .method("inputOptions", &PhMidiDeviceResource::inputOptions)
      .method("outputOptions", &PhMidiDeviceResource::outputOptions)
      .property("input", &PhMidiDeviceResource::input,
                &PhMidiDeviceResource::setInput)
      .meta(PhMeta::OptionsMethod, "inputOptions")
      .meta(PhMeta::Description,
            "The port to listen to: a controller, a keyboard, a source of "
            "MIDI timecode. Empty for none.")
      .property("output", &PhMidiDeviceResource::output,
                &PhMidiDeviceResource::setOutput)
      .meta(PhMeta::OptionsMethod, "outputOptions")
      .meta(PhMeta::Description,
            "The port to play: an instrument, or a controller's own lights "
            "and motor faders. Empty for none.")
      .readOnlyProperty("lastMessage", &PhMidiDeviceResource::lastMessage)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The last thing heard. Move a knob to see which it is.")
      .readOnlyProperty("timecode", &PhMidiDeviceResource::timecode)
      .meta(PhMeta::Transient)
      .method("sendNote", &PhMidiDeviceResource::sendNote)
      .meta(PhMeta::Description,
            "Play a note: channel 1 to 16, note 0 to 127 (60 is middle C), "
            "velocity 0 to 1; 0 lets it go.")
      .method("sendControl", &PhMidiDeviceResource::sendControl)
      .meta(PhMeta::Description,
            "Send a controller: channel 1 to 16, controller 0 to 127, level "
            "0 to 1.")
      .method("sendProgram", &PhMidiDeviceResource::sendProgram)
      .meta(PhMeta::Description,
            "Choose a program: channel 1 to 16, program 0 to 127.")
      .method("control", &PhMidiDeviceResource::control)
      .meta(PhMeta::Description,
            "Where a controller was last heard to be, 0 to 1; NaN before it "
            "was moved. Channel 0 is any.");
}
