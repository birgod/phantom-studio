#pragma once

#include <device/pin/PhPin.hpp>
#include "PhFirmata.hpp"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <vector>

// What the pins of one Firmata board are to do, and what they read, whether it
// is there or not. A claim stands from the moment it is made: a board takes
// seconds to start once its port opens, may be plugged in later, and may be
// reset by its button, and each time it is told all of it again.
//
// It moves no bytes itself. Whoever has the line gives it what arrived
// (hear), and sends what it has to say (waitToSend, take); only the newest
// value of a pin is ever said, so a slow line does not fall behind. Any
// thread.
class PhFirmataBoard {
public:
  using Clock = std::chrono::steady_clock;

  enum class Use {
    None, // let go: made an input, which drives nothing
    Input,
    Pullup,
    Output,
    Pwm,
    Analog,
  };
  struct Want {
    Use use = Use::None;
    bool level = false;
    float duty = 0.0f;
    int frequency = 0;
  };

  // ── Its pins ───────────────────────────────────────────────────────────
  // False with the reason when it is taken, or the board is known and has no
  // such pin.
  bool claim(int pin, const Want &want, std::string &why);
  void release(int pin);
  // Kept for when the board is there; false while it is not.
  bool setLevel(int pin, bool level);
  bool setDuty(int pin, float duty);
  bool setFrequency(int pin, int frequency);
  // False until the board has said.
  bool level(int pin, bool &level) const;
  bool voltage(int pin, float &voltage) const;

  bool claimI2c(std::string &why);
  void releaseI2c();
  // Waits for what is read. A write is not confirmed by the protocol.
  bool transfer(int address, const std::string &sent, std::string &received,
                size_t count);

  // As the board said, the last time it was there. Empty before.
  std::vector<PhPinInfo> pinMap() const;
  void setSampleInterval(int milliseconds);

  // ── Its line ───────────────────────────────────────────────────────────
  void begin(Clock::time_point now);
  // What leaves its pins driving nothing, to be sent last.
  std::string end();
  void hear(const std::string &bytes, Clock::time_point now);
  // What is due by time; every tenth of a second or so.
  void tick(Clock::time_point now);
  bool waitToSend(std::stop_token stop, std::chrono::milliseconds most);
  std::string take(Clock::time_point now);

  bool isReady() const;
  // "StandardFirmata 2.5"; empty before it said.
  std::string firmware() const;
  // Heard last; nothing before it is ready.
  Clock::time_point heardAt() const;
  // For a person: it does not answer, or a claimed pin cannot do it.
  std::string trouble(Clock::time_point now) const;

private:
  struct Line {
    Want want;
    // What it was told; -1: nothing yet.
    int mode = -1;
    int64_t value = -1;
    Clock::time_point toldAt;
    bool again = false; // an input to be told, and heard, anew
    // Of an input: what the port says counts once this many asks are answered.
    uint64_t fence = 0;
    bool known = false;
    bool level = false;
    float voltage = 0.0f;
  };
  struct Reply {
    int address = 0;
    std::optional<uint8_t> from;
    bool came = false;
    std::string bytes;
  };

  std::string refusal(int pin, const Want &want) const;
  std::pair<int, int64_t> target(int pin, const Want &want) const;
  Line *held(int pin);
  bool isUsed(int pin) const;
  void wakeSender();
  void heard(const PhFirmata::Message &message, Clock::time_point now);
  void restarted();
  void forgetTold();

  mutable std::mutex _mutex;
  std::condition_variable_any _send;
  std::condition_variable _replied;
  bool _dirty = false;

  std::map<int, Line> _lines;
  bool _i2c = false;
  int _sampleInterval = 20;

  std::vector<PhFirmata::Pin> _pins;
  std::string _firmware;

  PhFirmata::Reader _reader;
  std::string _outbox;
  Clock::time_point _begun;
  Clock::time_point _askedAt;
  Clock::time_point _readyAt;
  Clock::time_point _heardAt;
  bool _connected = false;
  bool _named = false;
  bool _ready = false;
  std::string _capabilities;
  std::string _mapping;
  // Versions asked for and answered, in order: what the board says after an
  // answer, it says knowing all it was told before the ask.
  uint64_t _asked = 0;
  uint64_t _answered = 0;
  int _toldInterval = 0;
  bool _toldI2c = false;
  std::optional<Reply> _reply;
  std::string _text;
};
