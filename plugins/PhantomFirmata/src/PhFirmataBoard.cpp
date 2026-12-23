#include "PhFirmataBoard.hpp"

#include <core/PhLog.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <utility>

using namespace std::chrono_literals;
using namespace PhFirmata;

namespace {

// Opening the port resets most boards, and one that is spoken to while its
// boot loader runs may stay in it. It says its name by itself when it starts;
// one with USB of its own was not reset, and is asked after this.
constexpr auto kStarts = 2500ms;
constexpr auto kAsksAgain = 1000ms;
constexpr auto kGivesUp = 9s;
// An answer to being asked, not a board that started again.
constexpr auto kLateAnswers = 3s;
constexpr auto kAsksAlive = 2s;
constexpr auto kInputAnswers = 1s;
constexpr auto kI2cAnswers = 500ms;

// The board makes a servo's 50 pulses a second whatever it is asked, so a
// signal as slow as this is one.
constexpr int kServoFrequency = 100;
constexpr int kMinPulse = 500; // microseconds
constexpr int kMaxPulse = 2500;
// Arduino's Servo takes a smaller number for degrees.
constexpr int kLeastAsPulse = 544;

// What StandardFirmata has room for in one message, and Arduino's Wire in one
// read.
constexpr size_t kMostWritten = 30;
constexpr size_t kMostRead = 32;

constexpr int kMostChannels = 16;

std::string nameOf(int number, const Pin &pin) {
  const bool digital = pin.can(Input) || pin.can(Output);
  std::string more;
  if (pin.channel >= 0)
    more = std::format("A{}", pin.channel);
  if (!digital)
    return more.empty() ? std::to_string(number) : more;
  if (pin.can(Pwm))
    more += more.empty() ? "PWM" : ", PWM";
  return more.empty() ? std::format("D{}", number)
                      : std::format("D{} ({})", number, more);
}

bool isInput(PhFirmataBoard::Use use) {
  return use == PhFirmataBoard::Use::Input ||
         use == PhFirmataBoard::Use::Pullup;
}

} // namespace

// ── Its pins ─────────────────────────────────────────────────────────────

std::string PhFirmataBoard::refusal(int pin, const Want &want) const {
  if (_pins.empty())
    return {}; // it has not said yet
  if (pin < 0 || pin >= static_cast<int>(_pins.size()) ||
      _pins[pin].modes.empty())
    return std::format("it has no pin {}", pin);
  const Pin &there = _pins[pin];
  const std::string name = nameOf(pin, there);
  if (_i2c && want.use != Use::None && there.can(I2c))
    return std::format("{} is in use for I2C", name);
  switch (want.use) {
  case Use::None:
    return {};
  case Use::Input:
    return there.can(Input) ? "" : std::format("{} is no input", name);
  case Use::Pullup:
    return there.can(Pullup) ? "" : std::format("{} has no pull-up", name);
  case Use::Output:
    return there.can(Output) ? "" : std::format("{} is no output", name);
  case Use::Pwm:
    if (want.frequency <= kServoFrequency)
      return there.can(Servo) ? ""
                              : std::format("{} drives no servo, and no PWM as "
                                            "slow as {} Hz",
                                            name, want.frequency);
    return there.can(Pwm)
               ? ""
               : std::format("{} has no PWM{}", name,
                             there.can(Servo) ? ", only a servo's 50 Hz" : "");
  case Use::Analog:
    return there.can(Analog) && there.channel >= 0 &&
                   there.channel < kMostChannels
               ? ""
               : std::format("{} is no analog input", name);
  }
  return {};
}

PhFirmataBoard::Line *PhFirmataBoard::held(int pin) {
  const auto it = _lines.find(pin);
  return it != _lines.end() && it->second.want.use != Use::None ? &it->second
                                                                : nullptr;
}

bool PhFirmataBoard::isUsed(int pin) const {
  const auto it = _lines.find(pin);
  return it != _lines.end() && it->second.want.use != Use::None;
}

void PhFirmataBoard::wakeSender() {
  _dirty = true;
  _send.notify_all();
}

bool PhFirmataBoard::claim(int pin, const Want &want, std::string &why) {
  std::lock_guard lock(_mutex);
  if (pin < 0 || pin > 127) {
    why = std::format("it has no pin {}", pin);
    return false;
  }
  if (isUsed(pin)) {
    why = std::format("pin {} is already in use", pin);
    return false;
  }
  why = refusal(pin, want);
  if (!why.empty())
    return false;
  Line &line = _lines[pin];
  line.want = want;
  line.known = false;
  line.again = true;
  wakeSender();
  return true;
}

void PhFirmataBoard::release(int pin) {
  std::lock_guard lock(_mutex);
  const auto it = _lines.find(pin);
  if (it == _lines.end())
    return;
  if (it->second.mode < 0)
    _lines.erase(it); // it never heard of it
  else
    it->second.want = {};
  wakeSender();
}

bool PhFirmataBoard::setLevel(int pin, bool level) {
  std::lock_guard lock(_mutex);
  Line *line = held(pin);
  if (!line || line->want.use != Use::Output)
    return false;
  if (std::exchange(line->want.level, level) != level)
    wakeSender();
  return _ready;
}

bool PhFirmataBoard::setDuty(int pin, float duty) {
  std::lock_guard lock(_mutex);
  Line *line = held(pin);
  if (!line || line->want.use != Use::Pwm || !std::isfinite(duty))
    return false;
  duty = std::clamp(duty, 0.0f, 1.0f);
  if (std::exchange(line->want.duty, duty) != duty)
    wakeSender();
  return _ready;
}

bool PhFirmataBoard::setFrequency(int pin, int frequency) {
  std::lock_guard lock(_mutex);
  Line *line = held(pin);
  if (!line || line->want.use != Use::Pwm)
    return false;
  if (std::exchange(line->want.frequency, frequency) != frequency)
    wakeSender();
  return refusal(pin, line->want).empty() && _ready;
}

bool PhFirmataBoard::level(int pin, bool &level) const {
  std::lock_guard lock(_mutex);
  const auto it = _lines.find(pin);
  if (it == _lines.end())
    return false;
  const Line &line = it->second;
  if (line.want.use == Use::Output) {
    level = line.want.level;
    return true;
  }
  level = line.level;
  return isInput(line.want.use) && line.known;
}

bool PhFirmataBoard::voltage(int pin, float &voltage) const {
  std::lock_guard lock(_mutex);
  const auto it = _lines.find(pin);
  if (it == _lines.end() || it->second.want.use != Use::Analog ||
      !it->second.known)
    return false;
  voltage = it->second.voltage;
  return true;
}

bool PhFirmataBoard::claimI2c(std::string &why) {
  std::lock_guard lock(_mutex);
  if (_i2c) {
    why = "its one I2C bus is already in use";
    return false;
  }
  bool has = _pins.empty();
  for (size_t pin = 0; pin < _pins.size(); ++pin) {
    if (!_pins[pin].can(I2c))
      continue;
    has = true;
    if (isUsed(static_cast<int>(pin))) {
      why = std::format("{}, which its I2C bus needs, is in use",
                        nameOf(static_cast<int>(pin), _pins[pin]));
      return false;
    }
  }
  if (!has) {
    why = "it has no I2C";
    return false;
  }
  _i2c = true;
  return true;
}

void PhFirmataBoard::releaseI2c() {
  std::lock_guard lock(_mutex);
  _i2c = false;
}

bool PhFirmataBoard::transfer(int address, const std::string &sent,
                              std::string &received, size_t count) {
  received.clear();
  std::unique_lock lock(_mutex);
  if (!_ready || !_i2c || address < 0 || address > 127 ||
      (sent.empty() && count == 0))
    return false;
  if (sent.size() > kMostWritten || count > kMostRead) {
    PH_LOG_WARN("firmata: an I2C transfer writes {} bytes at most and reads {}",
                kMostWritten, kMostRead);
    return false;
  }
  if (!std::exchange(_toldI2c, true))
    _outbox += i2cConfig();
  const bool fromRegister = count > 0 && sent.size() == 1;
  if (!sent.empty() && !fromRegister)
    _outbox += i2cWrite(address, sent);
  if (count > 0) {
    _reply.emplace();
    _reply->address = address;
    if (fromRegister)
      _reply->from = static_cast<uint8_t>(sent[0]);
    _outbox += i2cRead(address, _reply->from, count);
  }
  wakeSender();
  if (count == 0)
    return true;
  _replied.wait_for(lock, kI2cAnswers, [&] { return !_reply || _reply->came; });
  if (_reply)
    received = std::move(_reply->bytes);
  _reply.reset();
  return received.size() == count;
}

std::vector<PhPinInfo> PhFirmataBoard::pinMap() const {
  std::lock_guard lock(_mutex);
  std::vector<PhPinInfo> map;
  for (int number = 0; number < static_cast<int>(_pins.size()); ++number) {
    const Pin &pin = _pins[number];
    const bool analog =
        pin.can(Analog) && pin.channel >= 0 && pin.channel < kMostChannels;
    if (!pin.can(Input) && !pin.can(Output) && !analog)
      continue;
    PhPinInfo info;
    info.number = number;
    info.label = nameOf(number, pin);
    info.supportsPwm = pin.can(Pwm) || pin.can(Servo);
    info.supportsAnalog = analog;
    map.push_back(std::move(info));
  }
  return map;
}

void PhFirmataBoard::setSampleInterval(int milliseconds) {
  std::lock_guard lock(_mutex);
  if (std::exchange(_sampleInterval, milliseconds) != milliseconds)
    wakeSender();
}

// ── Its line ─────────────────────────────────────────────────────────────

void PhFirmataBoard::forgetTold() {
  std::erase_if(_lines,
                [](const auto &it) { return it.second.want.use == Use::None; });
  for (auto &[pin, line] : _lines) {
    line.mode = -1;
    line.value = -1;
    line.fence = 0;
    line.known = false;
  }
  _outbox.clear();
  _asked = _answered = 0;
  _toldInterval = 0;
  _toldI2c = false;
  _reply.reset();
  _replied.notify_all();
}

void PhFirmataBoard::begin(Clock::time_point now) {
  std::lock_guard lock(_mutex);
  forgetTold();
  _reader = {};
  _begun = now;
  _askedAt = {};
  _heardAt = {};
  _connected = true;
  _named = _ready = false;
  _capabilities.clear();
  _mapping.clear();
}

std::string PhFirmataBoard::end() {
  std::lock_guard lock(_mutex);
  std::string last;
  for (const auto &[pin, line] : _lines)
    if (line.mode >= 0 && line.mode != Input)
      last += setMode(pin, Input);
  forgetTold();
  _connected = _ready = false;
  return last;
}

void PhFirmataBoard::restarted() {
  PH_LOG_INFO("firmata: {} started again", _firmware);
  forgetTold();
  wakeSender();
}

void PhFirmataBoard::hear(const std::string &bytes, Clock::time_point now) {
  std::lock_guard lock(_mutex);
  if (!_connected)
    return;
  const auto messages = _reader.feed(bytes);
  for (const Message &message : messages)
    heard(message, now);
  if (_ready && !messages.empty())
    _heardAt = now;
}

void PhFirmataBoard::heard(const Message &message, Clock::time_point now) {
  switch (message.kind) {
  case Version:
    if (_ready && _answered < _asked)
      ++_answered;
    return;

  case DigitalPort: {
    const int levels = numberIn(message.data);
    for (int bit = 0; bit < 8; ++bit) {
      Line *line = held(message.channel * 8 + bit);
      if (!line || !isInput(line->want.use) || line->mode < 0 || line->again ||
          _answered < line->fence)
        continue;
      line->level = (levels >> bit & 1) != 0;
      line->known = true;
    }
    return;
  }

  case AnalogValue:
    for (auto &[pin, line] : _lines) {
      if (line.want.use != Use::Analog || line.mode < 0 || line.again ||
          pin >= static_cast<int>(_pins.size()) ||
          _pins[pin].channel != message.channel)
        continue;
      const int bits = std::clamp(_pins[pin].modes.at(Analog), 1, 14);
      line.voltage = std::min(1.0f, static_cast<float>(numberIn(message.data)) /
                                        static_cast<float>((1 << bits) - 1));
      line.known = true;
    }
    return;

  case Sysex:
    break;
  default:
    return;
  }

  switch (message.feature) {
  case Firmware:
    _firmware = firmwareIn(message.data);
    if (_ready) {
      if (now - _readyAt > kLateAnswers)
        restarted();
    } else if (!std::exchange(_named, true)) {
      _outbox += askPins();
      _askedAt = now;
      wakeSender();
    }
    return;

  case CapabilityResponse:
  case MappingResponse:
    if (_ready)
      return;
    (message.feature == MappingResponse ? _mapping : _capabilities) =
        message.data;
    if (_mapping.empty() || _capabilities.empty())
      return;
    _pins = pinsIn(_capabilities);
    readMapping(_mapping, _pins);
    _ready = true;
    _readyAt = _askedAt = now;
    wakeSender();
    return;

  case I2cReply:
    if (_reply && !_reply->came &&
        (numberIn(message.data) & 0x7F) == _reply->address &&
        (!_reply->from || numberIn(message.data, 2) == *_reply->from)) {
      _reply->bytes = bytesIn(message.data, 4);
      _reply->came = true;
      _replied.notify_all();
    }
    return;

  case Text:
    if (std::string text = bytesIn(message.data); text != _text) {
      PH_LOG_INFO("firmata: {} says \"{}\"", _firmware, text);
      _text = std::move(text);
    }
    return;

  default:
    return;
  }
}

void PhFirmataBoard::tick(Clock::time_point now) {
  std::lock_guard lock(_mutex);
  if (!_connected)
    return;
  if (!_ready) {
    if (now - _begun < kStarts || now - _askedAt < kAsksAgain)
      return;
    _outbox += _named ? askPins() : askFirmware();
    _askedAt = now;
    wakeSender();
    return;
  }
  if (now - _askedAt >= kAsksAlive) {
    _outbox += askVersion();
    ++_asked;
    _askedAt = now;
    wakeSender();
  }
  // One whose answer was lost on the way would be waited for until it changes.
  for (auto &[pin, line] : _lines)
    if ((isInput(line.want.use) || line.want.use == Use::Analog) &&
        line.mode >= 0 && !line.known && !line.again &&
        now - line.toldAt >= kInputAnswers) {
      line.again = true;
      _answered = _asked; // what has not come by now does not
      wakeSender();
    }
}

bool PhFirmataBoard::waitToSend(std::stop_token stop,
                                std::chrono::milliseconds most) {
  std::unique_lock lock(_mutex);
  return _send.wait_for(lock, stop, most, [&] { return _dirty; });
}

std::pair<int, int64_t> PhFirmataBoard::target(int pin,
                                               const Want &want) const {
  switch (want.use) {
  case Use::None:
  case Use::Input:
    return {Input, -1};
  case Use::Pullup:
    return {Pullup, -1};
  case Use::Output:
    return {Output, want.level ? 1 : 0};
  case Use::Analog:
    return {Analog, -1};
  case Use::Pwm:
    break;
  }
  if (want.frequency > kServoFrequency) {
    const int bits = std::clamp(_pins[pin].modes.at(Pwm), 1, 31);
    const auto most = static_cast<double>((int64_t{1} << bits) - 1);
    return {Pwm, std::llround(want.duty * most)};
  }
  if (want.duty <= 0.0f || want.frequency <= 0)
    return {Output, 0}; // no pulses: the servo is limp
  const int pulse = static_cast<int>(std::clamp<double>(
      std::round(want.duty * 1e6 / want.frequency), kMinPulse, kMaxPulse));
  if (pulse >= kLeastAsPulse)
    return {Servo, pulse};
  return {Servo,
          std::lround((pulse - kMinPulse) * 180.0 / (kMaxPulse - kMinPulse))};
}

std::string PhFirmataBoard::take(Clock::time_point now) {
  std::lock_guard lock(_mutex);
  _dirty = false;
  std::string out = std::exchange(_outbox, {});
  if (!_ready)
    return out;

  if (_toldInterval != _sampleInterval) {
    out += samplingInterval(_sampleInterval);
    _toldInterval = _sampleInterval;
  }

  std::set<int> written, read; // ports
  std::vector<Line *> asked;
  for (auto it = _lines.begin(); it != _lines.end();) {
    const int pin = it->first;
    Line &line = it->second;
    if (!refusal(pin, line.want).empty()) {
      ++it; // trouble() says so
      continue;
    }
    const auto [mode, value] = target(pin, line.want);
    const bool listens = isInput(line.want.use) || line.want.use == Use::Analog;
    if (line.mode != mode || (listens && line.again)) {
      if (line.mode == Analog && mode != Analog)
        out += reportAnalog(_pins[pin].channel, false);
      if (mode == Servo)
        out += servoConfig(pin, kMinPulse, kMaxPulse);
      out += setMode(pin, mode);
      if (mode == Analog)
        out += reportAnalog(_pins[pin].channel, true);
      if (isInput(line.want.use)) {
        read.insert(pin / 8);
        asked.push_back(&line);
      }
      line.mode = mode;
      line.value = -1;
      line.known = false;
      line.toldAt = now;
    }
    line.again = false;
    if (line.value != value) {
      // Right behind its mode: a servo starts at its middle until it is told.
      if (mode == Output)
        written.insert(pin / 8);
      else
        out += analogValue(pin, static_cast<uint32_t>(value));
      line.value = value;
    }
    it = line.want.use == Use::None ? _lines.erase(it) : std::next(it);
  }

  for (const int port : written) {
    uint8_t levels = 0;
    for (const auto &[pin, line] : _lines)
      if (pin / 8 == port && line.mode == Output && line.value == 1)
        levels |= static_cast<uint8_t>(1 << pin % 8);
    out += digitalPort(port, levels);
  }

  // A port already reporting may have one on its way from before these pins
  // were inputs, which has them low. The answer to this ask is behind it.
  if (!asked.empty()) {
    out += askVersion();
    ++_asked;
    for (Line *line : asked)
      line->fence = _asked;
    for (const int port : read)
      out += reportPort(port);
  }
  return out;
}

bool PhFirmataBoard::isReady() const {
  std::lock_guard lock(_mutex);
  return _ready;
}

std::string PhFirmataBoard::firmware() const {
  std::lock_guard lock(_mutex);
  return _firmware;
}

PhFirmataBoard::Clock::time_point PhFirmataBoard::heardAt() const {
  std::lock_guard lock(_mutex);
  return _heardAt;
}

std::string PhFirmataBoard::trouble(Clock::time_point now) const {
  std::lock_guard lock(_mutex);
  if (!_connected)
    return {};
  if (!_ready) {
    if (now - _begun < kGivesUp)
      return {};
    return _named ? "it does not say what its pins can do. Its Firmata is too "
                    "old: upload a newer one"
                  : "nothing there answers as Firmata does. Upload "
                    "StandardFirmata to the board (in the Arduino IDE, File > "
                    "Examples > Firmata), and give the baud rate it uses";
  }
  std::string list;
  for (const auto &[pin, line] : _lines)
    if (const std::string why = refusal(pin, line.want); !why.empty())
      list += (list.empty() ? "" : "; ") + why;
  return list;
}
