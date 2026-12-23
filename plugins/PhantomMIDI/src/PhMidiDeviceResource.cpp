#include "PhMidiDeviceResource.hpp"

#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/dsp/PhAudioNotes.hpp>
#include <core/PhArrivalClock.hpp>
#include <core/PhHostClock.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMidiClock.hpp"
#include "PhMidiPorts.hpp"
#include "PhMidiTimecode.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <condition_variable>
#include <deque>
#include <format>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>
#include <vector>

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
constexpr size_t kBytesHistory = 64;
// How often it is looked whether something is due, while there is a score to
// play or a clock to send.
constexpr auto kTick = std::chrono::milliseconds(1);
// How long a computer that was held up goes on with the last frame it gave.
constexpr int64_t kFramesHeldUp = 48000;

using Key = std::pair<int, int>; // channel, note

PhAudioServer *mix() {
  return PhEngine::instance().findSubsystem<PhAudioServer>();
}

struct Outgoing {
  PhMidiMessage message;
  std::vector<uint8_t> bytes; // in its place, when there are any
};

// What a graph plays on the output (PhMidiDeviceResource::addScore).
struct Score {
  std::shared_ptr<const PhAudioEventLog> log;
  int channel = 0;
  uint64_t place = 0;
  // One that was read and is not due yet.
  std::optional<PhAudioEvent> next;
  int64_t nextFrame = 0;
  std::map<Key, uint32_t> on; // which note has the key down

  int channelOf(const PhAudioEvent &event) const {
    return channel > 0 ? channel : std::clamp<int>(event.channel, 1, 16);
  }

  void end(std::deque<Outgoing> &out) {
    for (const auto &[key, note] : on)
      out.push_back({{PhMidiType::NoteOff, key.first, key.second, 0}, {}});
    on.clear();
  }

  void play(const PhAudioEvent &event, std::deque<Outgoing> &out) {
    const int to = channelOf(event);
    const int number = std::clamp<int>(event.number, 0, 127);
    const Key key{to, number};
    const auto add = [&](PhMidiType type, int which, float level) {
      out.push_back(
          {{type, to, which, PhMidiMessage::valueOf(type, level)}, {}});
    };
    switch (event.type) {
    case PhAudioEventType::NoteOn:
      // An instrument has one of each key: it is let go to be struck again.
      if (on.contains(key))
        add(PhMidiType::NoteOff, number, 0.0f);
      on[key] = event.note;
      add(PhMidiType::NoteOn, number, std::max(event.value, 1.0f / 127.0f));
      break;
    case PhAudioEventType::NoteOff:
      if (const auto held = on.find(key);
          held != on.end() && held->second == event.note) {
        on.erase(held);
        add(PhMidiType::NoteOff, number, event.value);
      }
      break;
    case PhAudioEventType::Control:
      add(PhMidiType::Control, number, event.value);
      break;
    case PhAudioEventType::PitchBend:
      add(PhMidiType::PitchBend, 0, event.value * 0.5f + 0.5f);
      break;
    case PhAudioEventType::Pressure:
      if (event.note != 0)
        add(PhMidiType::PolyPressure, number, event.value);
      else
        add(PhMidiType::ChannelPressure, 0, event.value);
      break;
    case PhAudioEventType::Silence:
      end(out);
      break;
    case PhAudioEventType::Program:
      add(PhMidiType::Program, number, 0.0f);
      break;
    }
  }

  // Everything that is heard by `frame`.
  void run(int64_t frame, std::deque<Outgoing> &out) {
    for (;;) {
      if (!next) {
        PhAudioEvent event;
        if (!log->read(place, event, nextFrame))
          return;
        next = event;
      }
      if (nextFrame > frame)
        return;
      play(*next, out);
      next.reset();
    }
  }

  // There is no port: what was meant for it is past, and no key is down.
  void skip() {
    place = log->end();
    next.reset();
    on.clear();
  }
};

// What the parts of a control's name mean.
struct Named {
  PhMidiType type = PhMidiType::Control;
  int channel = 0; // 0 is any
  int number = 0;
};
struct Kind {
  std::string_view prefix;
  PhMidiType type;
  int most; // its highest number; -1 for one that has none
};
constexpr Kind kKinds[] = {
    {"cc", PhMidiType::Control, 127},
    {"note", PhMidiType::NoteOn, 127},
    {"bend", PhMidiType::PitchBend, -1},
    {"pressure", PhMidiType::ChannelPressure, -1},
    {"nrpn", PhMidiType::NonRegistered, 16383},
    {"rpn", PhMidiType::Registered, 16383},
};

// All of `text` as a number; -1 when it is none.
int numberIn(std::string_view text) {
  int number = -1;
  const auto end = text.data() + text.size();
  const auto read = std::from_chars(text.data(), end, number);
  return read.ec == std::errc() && read.ptr == end ? number : -1;
}

std::optional<Named> controlNamed(std::string_view name) {
  Named named;
  if (const size_t at = name.find("_ch"); at != std::string_view::npos) {
    named.channel = numberIn(name.substr(at + 3));
    if (named.channel < 1 || named.channel > 16)
      return std::nullopt;
    name = name.substr(0, at);
  }
  for (const Kind &kind : kKinds) {
    if (!name.starts_with(kind.prefix))
      continue;
    const std::string_view rest = name.substr(kind.prefix.size());
    if (kind.most < 0 && !rest.empty())
      continue;
    named.type = kind.type;
    named.number = kind.most < 0 ? 0 : numberIn(rest);
    if (named.number < 0 || named.number > std::max(kind.most, 0))
      continue;
    return named;
  }
  return std::nullopt;
}

// Empty for what is no control: a program, or a key let go.
std::string nameOfControl(const PhMidiMessage &message) {
  for (const Kind &kind : kKinds)
    if (kind.type == message.type)
      return kind.most < 0
                 ? std::format("{}_ch{}", kind.prefix, message.channel)
                 : std::format("{}{}_ch{}", kind.prefix, message.number,
                               message.channel);
  return {};
}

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
  std::shared_ptr<PhMidiBytesSensor> exclusives =
      std::make_shared<PhMidiBytesSensor>("SysEx", kBytesHistory);

  // ── Heard ───────────────────────────────────────────────────────────────
  // By channel, 0 being the latest of any.
  struct Heard {
    std::array<std::optional<float>, 128> controls;
    std::optional<float> pressure;
    std::optional<float> bend;
  };
  std::array<Heard, 17> heard;
  // By kind, channel and number: those a controller's 7 bits are not enough
  // for, and the keys' pressures.
  std::map<std::tuple<PhMidiType, int, int>, float> finer;
  PhMidiParameters parameters;
  std::set<Key> down;
  std::string lastMessage;
  PhControlDeviceResource::Moved moved;
  uint64_t sequence = 0;

  // The timecode.
  PhMidiTimecodeReader reader;
  PhArrivalClock clock;
  PhTimecodeFrame last;
  uint64_t timecodeSequence = 0;
  int64_t lastPieceNs = 0;
  std::string timecode;

  // The clock.
  bool followsClock = false;
  PhMidiClockReader beats;

  // The notes, for the mix.
  std::shared_ptr<PhAudioEventLog> played = std::make_shared<PhAudioEventLog>();
  std::map<Key, uint32_t> names;
  int64_t playedFrame = 0; // of the last

  // ── To play ─────────────────────────────────────────────────────────────
  std::condition_variable wake;
  bool playing = false; // an output is open
  std::deque<Outgoing> queue;
  std::vector<Score> scores;
  bool sendsClock = false;
  PhMidiClockWriter clockOut;
  PhMidiTimecodeWriter timecodeOut;

  bool hasTimedWork() const {
    return playing && (!scores.empty() || (sendsClock && !followsClock) ||
                       timecodeOut.isRunning());
  }

  // Under the lock: puts what is due in the queue.
  void queueWhatIsDue() {
    auto *server = mix();
    if (server) {
      const double now = server->mixTime();
      const auto frame =
          static_cast<int64_t>(std::floor(now * server->sampleRate()));
      for (Score &score : scores)
        score.run(frame, queue);
      if (sendsClock && !followsClock) {
        // One that is told to play from a moment still to come stands until
        // then.
        const PhMusicalClock &music = server->music();
        const double at = music.positionAt(now);
        const bool moves =
            music.isPlaying() && music.positionAt(now + 0.002) > at;
        for (auto &bytes : clockOut.update(moves, at))
          queue.push_back({{}, std::move(bytes)});
      }
    }
    for (auto &bytes : timecodeOut.update(PhHostClock::now()))
      queue.push_back({{}, std::move(bytes)});
  }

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
    if (size > 0 && bytes[0] == 0xF0) {
      PhMidiBytesFrame frame;
      frame.stamp.sequence = exclusives->frameCount() + 1;
      frame.stamp.hostTimeNs = now;
      frame.bytes.assign(bytes, bytes + size);
      lastMessage = std::format("SysEx, {} bytes", size);
      exclusives->publish(std::move(frame));
      return;
    }
    if (followsClock)
      if (const auto reading = beats.take(bytes, size, now))
        followClock(*reading, now);
    if (const auto message = phMidiParse(bytes, size)) {
      // Ahead of the last of the controllers it is made of.
      if (const auto whole = parameters.take(*message)) {
        const std::string before = lastMessage;
        take(*whole, now);
        if (whole->type == PhMidiType::Control14)
          lastMessage = before; // it may as well be two knobs
        else {
          const std::string said = lastMessage;
          const std::string control = moved.name;
          take(*message, now);
          lastMessage = said;
          moved.name = control;
          return;
        }
      }
      take(*message, now);
    }
  }

  void followClock(const PhMidiClockReader::Reading &reading, int64_t now) {
    auto *server = mix();
    if (!server)
      return;
    PhMusicalClock &music = server->music();
    switch (reading.what) {
    case PhMidiClockReader::Reading::What::Beat:
      music.follow(reading.quarter,
                   server->mixTime() -
                       static_cast<double>(now - reading.timeNs) * 1e-9,
                   reading.tempo);
      break;
    case PhMidiClockReader::Reading::What::Stopped:
      music.stop();
      break;
    case PhMidiClockReader::Reading::What::Moved:
      music.stop();
      music.seek(reading.quarter);
      break;
    }
  }

  // Under the lock, which makes it the log's one writer.
  void tellTheMix(const PhMidiMessage &message) {
    auto *server = mix();
    if (!server)
      return;
    PhAudioEvent event;
    event.channel = static_cast<int16_t>(message.channel);
    event.number = static_cast<int16_t>(message.number);
    event.value = message.level();
    const Key key{message.channel, message.number};
    const auto named = names.find(key);
    int64_t frame = server->liveFrame();
    // Never before the one before, as when the blocks become shorter.
    if (frame < playedFrame && playedFrame - frame < kFramesHeldUp)
      frame = playedFrame;
    playedFrame = frame;
    switch (message.type) {
    case PhMidiType::NoteOn:
      if (named != names.end()) {
        PhAudioEvent end = event;
        end.type = PhAudioEventType::NoteOff;
        end.note = named->second;
        end.value = 0.0f;
        played->add(end, frame);
      }
      event.type = PhAudioEventType::NoteOn;
      event.note = phNextNote();
      names[key] = event.note;
      break;
    case PhMidiType::NoteOff:
      if (named == names.end())
        return;
      event.type = PhAudioEventType::NoteOff;
      event.note = named->second;
      names.erase(named);
      break;
    case PhMidiType::PolyPressure:
      if (named == names.end())
        return;
      event.type = PhAudioEventType::Pressure;
      event.note = named->second;
      break;
    case PhMidiType::ChannelPressure:
      event.type = PhAudioEventType::Pressure;
      break;
    case PhMidiType::PitchBend:
      event.type = PhAudioEventType::PitchBend;
      event.value = event.value * 2.0f - 1.0f;
      break;
    case PhMidiType::Control:
      event.type = PhAudioEventType::Control;
      break;
    case PhMidiType::Program:
      event.type = PhAudioEventType::Program;
      break;
    default:
      return;
    }
    played->add(event, frame);
  }

  void take(const PhMidiMessage &message, int64_t now) {
    tellTheMix(message);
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
    case PhMidiType::NoteOff: {
      const bool on = message.type == PhMidiType::NoteOn;
      if (on)
        down.insert({message.channel, message.number});
      else
        down.erase({message.channel, message.number});
      for (const int channel : {0, message.channel})
        finer[{PhMidiType::NoteOn, channel, message.number}] =
            on ? message.level() : 0.0f;
      break;
    }
    case PhMidiType::PolyPressure:
    case PhMidiType::Control14:
    case PhMidiType::Registered:
    case PhMidiType::NonRegistered:
      for (const int channel : {0, message.channel})
        finer[{message.type, channel, message.number}] = message.level();
      break;
    default:
      break;
    }
    lastMessage = message.toString();
    if (std::string name = nameOfControl(message); !name.empty()) {
      moved.name = std::move(name);
      ++moved.count;
    }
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
      for (Score &score : _impl.scores)
        score.skip();
      _impl.clockOut.reset();
    }
    play(); // what was asked for before
    std::string why;
    for (const auto &[channel, note] : _sounding)
      _output->send(phMidiEncode({PhMidiType::NoteOff, channel, note, 0}), why);
    // Its thread takes the lock, so it goes without it.
    _input.reset();
    std::lock_guard lock(_impl.mutex);
    _impl.stopTimecode();
    _impl.beats.reset();
    _impl.parameters = {};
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
      for (Score &score : _impl.scores)
        score.skip();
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
      const bool timed = _impl.hasTimedWork();
      _impl.wake.wait_for(lock, timed ? std::min(budget, kTick) : budget, [&] {
        return !_impl.queue.empty() || (!timed && _impl.hasTimedWork());
      });
      if (_impl.playing)
        _impl.queueWhatIsDue();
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
    std::deque<Outgoing> queue;
    {
      std::lock_guard lock(_impl.mutex);
      queue.swap(_impl.queue);
    }
    for (const auto &[message, raw] : queue) {
      std::string why;
      const auto all = raw.empty() ? phMidiMessages(message)
                                   : std::vector<std::vector<uint8_t>>{raw};
      for (const auto &bytes : all)
        if (!_output || !_output->send(bytes, why)) {
          _status.error(std::format("Cannot play {}: {}", _outputName, why));
          return false;
        }
      if (!raw.empty())
        continue;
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
  setSensors({_impl->midi, _impl->timecodes, _impl->exclusives});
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
    _impl->finer.clear();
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
  _impl->queue.push_back({message, {}});
  _impl->wake.notify_all();
  return true;
}

bool PhMidiDeviceResource::sendBytes(const std::string &hex) {
  auto bytes = phMidiFromHex(hex);
  if (!bytes || bytes->empty() || bytes->front() < 0x80)
    return false;
  // One message: only what ends an exclusive one is a status again.
  const bool isExclusive = bytes->front() == 0xF0;
  if (isExclusive && (bytes->size() < 2 || bytes->back() != 0xF7))
    return false;
  for (size_t i = 1; i + (isExclusive ? 1 : 0) < bytes->size(); ++i)
    if ((*bytes)[i] >= 0x80)
      return false;
  // A note among them is one that is let go like any other.
  if (bytes->front() < 0xF0) {
    const auto message = phMidiParse(bytes->data(), bytes->size());
    return message && send(*message);
  }
  std::lock_guard lock(_impl->mutex);
  if (!_impl->playing || _impl->queue.size() >= kMostQueued)
    return false;
  _impl->queue.push_back({{}, std::move(*bytes)});
  _impl->wake.notify_all();
  return true;
}

void PhMidiDeviceResource::sendTimecode(const PhTimecode &label, bool isRunning,
                                        int64_t timeNs) {
  std::lock_guard lock(_impl->mutex);
  _impl->timecodeOut.follow(label, isRunning, timeNs);
  _impl->wake.notify_all();
}

bool PhMidiDeviceResource::followsClock() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->followsClock;
}
void PhMidiDeviceResource::setFollowsClock(bool follows) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->followsClock == follows)
      return;
    _impl->followsClock = follows;
    _impl->beats.reset();
  }
  notifyPropertyChanged("followsClock");
}

bool PhMidiDeviceResource::sendsClock() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->sendsClock;
}
void PhMidiDeviceResource::setSendsClock(bool sends) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sendsClock == sends)
      return;
    _impl->sendsClock = sends;
    // What was told to play is told to stop.
    if (!sends && _impl->playing)
      for (auto &bytes : _impl->clockOut.update(false, 0.0))
        _impl->queue.push_back({{}, std::move(bytes)});
    _impl->clockOut.reset();
    _impl->wake.notify_all();
  }
  notifyPropertyChanged("sendsClock");
}

std::shared_ptr<const PhAudioEventLog> PhMidiDeviceResource::played() const {
  return _impl->played;
}

void PhMidiDeviceResource::addScore(std::shared_ptr<const PhAudioEventLog> log,
                                    int channel) {
  if (!log)
    return;
  removeScore(log);
  std::lock_guard lock(_impl->mutex);
  Score score;
  score.place = log->end();
  score.log = std::move(log);
  score.channel = std::clamp(channel, 0, 16);
  _impl->scores.push_back(std::move(score));
  _impl->wake.notify_all();
}

void PhMidiDeviceResource::removeScore(
    const std::shared_ptr<const PhAudioEventLog> &log) {
  std::lock_guard lock(_impl->mutex);
  std::erase_if(_impl->scores, [&](Score &score) {
    if (score.log != log)
      return false;
    if (_impl->playing)
      score.end(_impl->queue);
    return true;
  });
  _impl->wake.notify_all();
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
  case PhMidiType::NoteOn:
  case PhMidiType::PolyPressure:
  case PhMidiType::Control14:
  case PhMidiType::Registered:
  case PhMidiType::NonRegistered: {
    const auto found = _impl->finer.find({type, channel, number});
    return found == _impl->finer.end() ? std::nullopt
                                       : std::optional(found->second);
  }
  default:
    return std::nullopt;
  }
}

float PhMidiDeviceResource::control(int channel, int controller) const {
  return heard(PhMidiType::Control, channel, controller)
      .value_or(std::numeric_limits<float>::quiet_NaN());
}

bool PhMidiDeviceResource::hasControl(const std::string &name) const {
  return controlNamed(name).has_value();
}

std::optional<double>
PhMidiDeviceResource::controlValue(const std::string &name) const {
  const auto named = controlNamed(name);
  return named ? std::optional<double>(
                     heard(named->type, named->channel, named->number))
               : std::nullopt;
}

PhControlDeviceResource::Moved PhMidiDeviceResource::lastMoved() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->moved;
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
      .base<PhControlDeviceResource>()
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
      .property("followsClock", &PhMidiDeviceResource::followsClock,
                &PhMidiDeviceResource::setFollowsClock)
      .meta(PhMeta::Description,
            "The music keeps up with the MIDI clock heard on the input: "
            "started, stopped and as fast.")
      .property("sendsClock", &PhMidiDeviceResource::sendsClock,
                &PhMidiDeviceResource::setSendsClock)
      .meta(PhMeta::Description,
            "Sends the music's clock to the output, so that an instrument "
            "keeps up with it. Not while the clock is followed from here.")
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
      .method("sendBytes", &PhMidiDeviceResource::sendBytes)
      .meta(PhMeta::Description,
            "Send any message as hexadecimal, a system exclusive one from F0 "
            "to F7. False when it is none, or there is no output.")
      .method("control", &PhMidiDeviceResource::control)
      .meta(PhMeta::Description,
            "Where a controller was last heard to be, 0 to 1; NaN before it "
            "was moved. Channel 0 is any.");
}
