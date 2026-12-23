#include <device/pin/PhPinAccess.hpp>
#include <resource/device/PhPinActuatorResource.hpp>
#include "PhFirmata.hpp"
#include "PhFirmataBoard.hpp"
#include "PhFirmataBoardResource.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// No board is needed: messages are held against the protocol's document byte
// by byte, and the rest talks to an Uno made here, which does with them what
// StandardFirmata does.
namespace {

using namespace std::chrono_literals;
using namespace std::string_literals;
using Clock = std::chrono::steady_clock;
using Board = PhFirmataBoard;
using Use = PhFirmataBoard::Use;

std::string sysex(int feature, const std::string &data) {
  return "\xF0"s + static_cast<char>(feature) + data + "\xF7"s;
}

class Uno {
public:
  static constexpr int kPins = 20; // 14 digital, 6 analog

  struct Pin {
    int mode = PhFirmata::Output;
    bool level = false; // what is put on it, or it puts out
    int value = 0;      // PWM, or the servo's number
    int minPulse = 0, maxPulse = 0;
  };

  Uno() { reset(); }

  // Its button, or its port opened.
  void reset() {
    for (int i = 0; i < kPins; ++i) {
      const bool level = pins[i].level;
      pins[i] = {};
      pins[i].level = level && !driven[i] ? level : false;
      driven[i] = false;
    }
    reporting.clear();
    analogReporting.clear();
    modesSet = 0;
    interval = 19;
    _in.clear();
    say("\xF9\x02\x05"s);
    say(name());
  }

  static std::string name() {
    std::string data = "\x02\x05"s;
    for (const char c : "StandardFirmata.ino"s)
      data += std::string{c, '\0'};
    return sysex(0x79, data);
  }

  void hear(const std::string &bytes) {
    _in += bytes;
    for (;;) {
      if (_in.empty())
        return;
      const auto kind = static_cast<uint8_t>(_in[0]);
      size_t size = 0;
      if (kind == 0xF0) {
        const size_t end = _in.find('\xF7');
        if (end == std::string::npos)
          return;
        size = end + 1;
      } else if (kind == 0xF9) {
        size = 1;
      } else if (kind >= 0xC0 && kind < 0xE0) {
        size = 2;
      } else if (kind >= 0x80) {
        size = 3;
      } else {
        ADD_FAILURE() << "a byte outside a message: " << int(kind);
        size = 1;
      }
      if (_in.size() < size)
        return;
      const std::string message = _in.substr(0, size);
      _in.erase(0, size);
      obey(kind, message);
    }
  }

  std::string said() { return std::exchange(_out, {}); }
  void say(const std::string &bytes) { _out += bytes; }

  // What is outside puts a level on a pin.
  void put(int pin, bool level) {
    pins[pin].level = level;
    if (reporting[pin / 8])
      reportPort(pin / 8);
  }
  void measure(int channel, int value) {
    analog[channel] = value;
    if (analogReporting[channel])
      reportAnalog(channel);
  }

  std::map<int, Pin> pins;
  std::map<int, bool> driven;
  std::map<int, bool> reporting, analogReporting;
  std::map<int, int> analog;
  std::map<int, std::string> i2c; // registers by address
  std::vector<std::string> i2cWritten;
  int modesSet = 0;
  int interval = 0;
  bool answersI2c = true;

private:
  static int number(const std::string &message, size_t at) {
    return message[at] | message[at + 1] << 7;
  }
  static std::string pair(int value) {
    return {static_cast<char>(value & 0x7F), static_cast<char>(value >> 7)};
  }
  static bool isInput(int mode) {
    return mode == PhFirmata::Input || mode == PhFirmata::Pullup;
  }

  void reportPort(int port) {
    int levels = 0;
    for (int bit = 0; bit < 8; ++bit)
      if (const auto it = pins.find(port * 8 + bit);
          it != pins.end() && isInput(it->second.mode) && it->second.level)
        levels |= 1 << bit;
    say(static_cast<char>(0x90 | port) + pair(levels));
  }
  void reportAnalog(int channel) {
    say(static_cast<char>(0xE0 | channel) + pair(analog[channel]));
  }

  void obey(uint8_t kind, const std::string &message) {
    if (kind == 0xF9) {
      say("\xF9\x02\x05"s);
    } else if (kind == 0xF4) {
      ++modesSet;
      const int number = message[1];
      ASSERT_LT(number, kPins);
      Pin &pin = pins[number];
      if (isInput(pin.mode) != isInput(message[2]))
        pin.level = false;
      pin.mode = message[2];
      driven[number] = !isInput(pin.mode);
      if (number >= 14)
        analogReporting[number - 14] = pin.mode == PhFirmata::Analog;
    } else if (kind >= 0x90 && kind < 0xA0) {
      const int levels = number(message, 1);
      for (int bit = 0; bit < 8; ++bit) {
        const auto it = pins.find((kind & 0xF) * 8 + bit);
        if (it == pins.end())
          continue;
        if (it->second.mode == PhFirmata::Output)
          it->second.level = levels >> bit & 1;
        else if (it->second.mode == PhFirmata::Input && (levels >> bit & 1))
          it->second.mode = PhFirmata::Pullup;
      }
    } else if (kind >= 0xD0 && kind < 0xE0) {
      reporting[kind & 0xF] = message[1] != 0;
      if (message[1] != 0)
        reportPort(kind & 0xF);
    } else if (kind >= 0xC0 && kind < 0xD0) {
      analogReporting[kind & 0xF] = message[1] != 0;
      if (message[1] != 0)
        reportAnalog(kind & 0xF);
    } else if (kind >= 0xE0 && kind < 0xF0) {
      Pin &pin = pins[kind & 0xF];
      if (pin.mode == PhFirmata::Pwm || pin.mode == PhFirmata::Servo)
        pin.value = number(message, 1);
    } else if (kind == 0xF0) {
      obeySysex(message);
    }
  }

  void obeySysex(const std::string &message) {
    switch (static_cast<uint8_t>(message[1])) {
    case 0x79:
      say(name());
      break;
    case 0x6B: {
      std::string data;
      for (int i = 0; i < kPins; ++i) {
        if (i >= 2)
          data += "\x00\x01\x0B\x01\x01\x01"s;
        if (i >= 14)
          data += "\x02\x0A"s;
        if (i == 3 || i == 5 || i == 6 || i == 9 || i == 10 || i == 11)
          data += "\x03\x08"s;
        if (i >= 2 && i < 14)
          data += "\x04\x0E"s;
        if (i >= 18)
          data += "\x06\x01"s;
        data += "\x7F"s;
      }
      say(sysex(0x6C, data));
      break;
    }
    case 0x69: {
      std::string data;
      for (int i = 0; i < kPins; ++i)
        data += static_cast<char>(i >= 14 ? i - 14 : 127);
      say(sysex(0x6A, data));
      break;
    }
    case 0x70:
      pins[message[2]].minPulse = number(message, 3);
      pins[message[2]].maxPulse = number(message, 5);
      break;
    case 0x7A:
      interval = number(message, 2);
      break;
    case 0x76: {
      const int address = message[2];
      std::string data;
      for (size_t at = 4; at + 1 < message.size() - 1; at += 2)
        data += static_cast<char>(number(message, at));
      const int how = message[3] >> 3 & 3;
      if (how == 0) {
        i2cWritten.push_back(static_cast<char>(address) + data);
        break;
      }
      const bool from = data.size() == 2;
      const int reg = from ? static_cast<uint8_t>(data[0]) : 0;
      const auto count = static_cast<uint8_t>(data.back());
      if (!answersI2c)
        break;
      std::string reply = pair(address) + pair(reg);
      for (const char c : i2c[address].size() > static_cast<size_t>(reg)
                              ? i2c[address].substr(reg, count)
                              : std::string{})
        reply += pair(static_cast<uint8_t>(c));
      say(sysex(0x77, reply));
      break;
    }
    default:
      break;
    }
  }

  std::string _in, _out;
};

// A board and what talks to it, over a line that takes no time.
struct Desk {
  Uno uno;
  Board board;
  Clock::time_point now = Clock::now();

  // Everything both have to say, until neither has more.
  void settle() {
    for (int i = 0; i < 20; ++i) {
      const std::string down = board.take(now);
      uno.hear(down);
      const std::string up = uno.said();
      board.hear(up, now);
      if (down.empty() && up.empty())
        return;
    }
    ADD_FAILURE() << "they never stop talking";
  }
  void start() {
    board.begin(now);
    settle();
    ASSERT_TRUE(board.isReady());
  }
  void pass(std::chrono::milliseconds time) {
    for (const auto until = now + time; now < until;) {
      now += 100ms;
      board.tick(now);
      settle();
    }
  }
  bool claim(int pin, const Board::Want &want) {
    why.clear();
    return board.claim(pin, want, why);
  }
  std::string why;
};

Board::Want output(bool level = false) {
  return {.use = Use::Output, .level = level};
}
Board::Want input() { return {.use = Use::Input}; }
Board::Want pwm(float duty, int frequency = 1000) {
  return {.use = Use::Pwm, .duty = duty, .frequency = frequency};
}

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds most = 5s) {
  for (const auto end = Clock::now() + most; Clock::now() < end;) {
    if (is())
      return true;
    std::this_thread::sleep_for(2ms);
  }
  return is();
}

} // namespace

// ── The messages ─────────────────────────────────────────────────────────

TEST(PhFirmata, MessagesAreAsWritten) {
  EXPECT_EQ(PhFirmata::setMode(14, PhFirmata::Analog), "\xF4\x0E\x02"s);
  EXPECT_EQ(PhFirmata::reportAnalog(1, true), "\xC1\x01"s);
  EXPECT_EQ(PhFirmata::reportPort(1), "\xD1\x01"s);
  EXPECT_EQ(PhFirmata::digitalPort(1, 0x81), "\x91\x01\x01"s);
  EXPECT_EQ(PhFirmata::analogValue(9, 1500), "\xE9\x5C\x0B"s);
  // Beyond pin 15, or 14 bits, the long way.
  EXPECT_EQ(PhFirmata::analogValue(44, 255), "\xF0\x6F\x2C\x7F\x01\xF7"s);
  EXPECT_EQ(PhFirmata::analogValue(3, 0x4001), "\xF0\x6F\x03\x01\x00\x01\xF7"s);
  EXPECT_EQ(PhFirmata::samplingInterval(200), "\xF0\x7A\x48\x01\xF7"s);
  EXPECT_EQ(PhFirmata::servoConfig(9, 500, 2500),
            "\xF0\x70\x09\x74\x03\x44\x13\xF7"s);
  EXPECT_EQ(PhFirmata::i2cWrite(0x3C, "\xFF"), "\xF0\x76\x3C\x00\x7F\x01\xF7"s);
  EXPECT_EQ(PhFirmata::i2cRead(0x68, 0x3B, 6),
            "\xF0\x76\x68\x48\x3B\x00\x06\x00\xF7"s);
  EXPECT_EQ(PhFirmata::i2cRead(0x68, {}, 6), "\xF0\x76\x68\x08\x06\x00\xF7"s);
}

TEST(PhFirmata, MessagesAreFoundInAnyPieces) {
  // A boot loader's noise, a message cut short by another, and three whole.
  const std::string line = "\x14\x10\xE1\x05\xF0\x71\x91\x04\x01"s +
                           "\xF9\x02\x05"s + sysex(0x79, "\x02\x05\x41\x00"s);
  for (size_t piece = 1; piece <= line.size(); ++piece) {
    PhFirmata::Reader reader;
    std::vector<PhFirmata::Message> messages;
    for (size_t at = 0; at < line.size(); at += piece)
      for (auto &message : reader.feed(line.substr(at, piece)))
        messages.push_back(std::move(message));
    ASSERT_EQ(messages.size(), 3u) << piece;
    EXPECT_EQ(messages[0].kind, PhFirmata::DigitalPort);
    EXPECT_EQ(messages[0].channel, 1);
    EXPECT_EQ(PhFirmata::numberIn(messages[0].data), 0x84);
    EXPECT_EQ(messages[1].kind, PhFirmata::Version);
    EXPECT_EQ(messages[2].feature, PhFirmata::Firmware);
    EXPECT_EQ(PhFirmata::firmwareIn(messages[2].data), "A 2.5");
  }
}

TEST(PhFirmata, SaysWhatEachPinCanDo) {
  auto pins = PhFirmata::pinsIn("\x7F\x00\x01\x03\x08\x7F\x02\x0A\x7F"s);
  PhFirmata::readMapping("\x7F\x7F\x00"s, pins);
  ASSERT_EQ(pins.size(), 3u);
  EXPECT_TRUE(pins[0].modes.empty());
  EXPECT_EQ(pins[1].modes.at(PhFirmata::Pwm), 8);
  EXPECT_EQ(pins[1].channel, -1);
  EXPECT_TRUE(pins[2].can(PhFirmata::Analog));
  EXPECT_EQ(pins[2].channel, 0);
}

// ── A board ──────────────────────────────────────────────────────────────

TEST(PhFirmataBoard, NamesItsPins) {
  Desk desk;
  EXPECT_TRUE(desk.board.pinMap().empty());
  desk.start();
  EXPECT_EQ(desk.board.firmware(), "StandardFirmata 2.5");
  const auto map = desk.board.pinMap();
  ASSERT_EQ(map.size(), 18u); // 0 and 1 are its line
  EXPECT_EQ(map[0].number, 2);
  EXPECT_EQ(map[0].label, "D2");
  EXPECT_EQ(map[1].label, "D3 (PWM)");
  EXPECT_FALSE(map[1].supportsAnalog);
  EXPECT_EQ(map[12].label, "D14 (A0)");
  EXPECT_TRUE(map[12].supportsAnalog);
  EXPECT_EQ(phPinOptions(map, PhPinUse::Analog),
            "14\tD14 (A0)\n15\tD15 (A1)\n16\tD16 (A2)\n17\tD17 (A3)\n"
            "18\tD18 (A4)\n19\tD19 (A5)");
}

TEST(PhFirmataBoard, IsAskedItsNameWhenItSaysNothing) {
  Desk desk;
  desk.uno.said(); // it was running already
  desk.board.begin(desk.now);
  desk.pass(2s);
  EXPECT_FALSE(desk.board.isReady()) << "its boot loader may be running";
  desk.pass(1s);
  EXPECT_TRUE(desk.board.isReady());
}

TEST(PhFirmataBoard, SaysWhenNothingAnswers) {
  Board board;
  const auto now = Clock::now();
  board.begin(now);
  EXPECT_EQ(board.trouble(now + 5s), "");
  EXPECT_NE(board.trouble(now + 10s).find("StandardFirmata"),
            std::string::npos);
  EXPECT_EQ(board.heardAt(), Clock::time_point{});
}

TEST(PhFirmataBoard, DrivesOutputsOfOnePortApart) {
  Desk desk;
  desk.start();
  ASSERT_TRUE(desk.claim(8, output(true)));
  ASSERT_TRUE(desk.claim(9, output()));
  ASSERT_TRUE(desk.claim(10, {.use = Use::Pullup}));
  desk.settle();
  EXPECT_TRUE(desk.uno.pins[8].level);
  EXPECT_FALSE(desk.uno.pins[9].level);
  EXPECT_EQ(desk.uno.pins[10].mode, PhFirmata::Pullup);

  EXPECT_TRUE(desk.board.setLevel(9, true));
  desk.settle();
  EXPECT_TRUE(desk.uno.pins[8].level);
  EXPECT_TRUE(desk.uno.pins[9].level);

  // What has not changed is not said again.
  EXPECT_TRUE(desk.board.setLevel(9, true));
  EXPECT_EQ(desk.board.take(desk.now), "");
}

TEST(PhFirmataBoard, ReadsInputsOnceItHasSaid) {
  Desk desk;
  desk.start();
  desk.uno.pins[2].mode = PhFirmata::Input;
  desk.uno.put(2, true);
  ASSERT_TRUE(desk.claim(2, input()));
  bool level = false;
  EXPECT_FALSE(desk.board.level(2, level));
  desk.settle();
  ASSERT_TRUE(desk.board.level(2, level));
  EXPECT_TRUE(level);
  desk.uno.put(2, false);
  desk.settle();
  ASSERT_TRUE(desk.board.level(2, level));
  EXPECT_FALSE(level);
}

// A port that reports already has one on its way that knows nothing of a pin
// just claimed on it. Taken for its level, a button at rest would be a press.
TEST(PhFirmataBoard, AReportFromBeforeIsNotTheLevel) {
  Desk desk;
  desk.start();
  desk.uno.pins[2].mode = desk.uno.pins[3].mode = PhFirmata::Input;
  desk.uno.put(3, true);
  ASSERT_TRUE(desk.claim(2, input()));
  desk.settle();

  desk.uno.put(2, true); // reported with pin 3 not an input yet
  desk.uno.pins[3].mode = PhFirmata::Output;
  desk.uno.said();
  desk.uno.put(2, true);
  const std::string before = desk.uno.said();
  desk.uno.pins[3].mode = PhFirmata::Input;

  ASSERT_TRUE(desk.claim(3, input()));
  const std::string ask = desk.board.take(desk.now);
  desk.board.hear(before, desk.now);
  bool level = false;
  EXPECT_FALSE(desk.board.level(3, level));
  desk.uno.hear(ask);
  desk.settle();
  ASSERT_TRUE(desk.board.level(3, level));
  EXPECT_TRUE(level);
}

TEST(PhFirmataBoard, AnAnswerLostIsAskedForAgain) {
  Desk desk;
  desk.start();
  desk.uno.pins[2].mode = PhFirmata::Input;
  desk.uno.put(2, true);
  ASSERT_TRUE(desk.claim(2, input()));
  desk.uno.hear(desk.board.take(desk.now));
  desk.uno.said(); // lost
  bool level = false;
  desk.pass(500ms);
  EXPECT_FALSE(desk.board.level(2, level));
  desk.pass(5s);
  ASSERT_TRUE(desk.board.level(2, level));
  EXPECT_TRUE(level);
}

TEST(PhFirmataBoard, MeasuresVoltages) {
  Desk desk;
  desk.start();
  desk.uno.measure(0, 1023);
  ASSERT_TRUE(desk.claim(14, {.use = Use::Analog}));
  float voltage = -1.0f;
  EXPECT_FALSE(desk.board.voltage(14, voltage));
  desk.settle();
  ASSERT_TRUE(desk.board.voltage(14, voltage));
  EXPECT_FLOAT_EQ(voltage, 1.0f);
  desk.uno.measure(0, 341);
  desk.settle();
  ASSERT_TRUE(desk.board.voltage(14, voltage));
  EXPECT_NEAR(voltage, 1.0f / 3.0f, 1e-4f);
  EXPECT_EQ(desk.uno.interval, 20);
  desk.board.setSampleInterval(100);
  desk.settle();
  EXPECT_EQ(desk.uno.interval, 100);

  desk.board.release(14);
  desk.settle();
  EXPECT_FALSE(desk.uno.analogReporting[0]);
  EXPECT_FALSE(desk.board.voltage(14, voltage));
}

TEST(PhFirmataBoard, PutsOutPwmAtItsOwnResolution) {
  Desk desk;
  desk.start();
  ASSERT_TRUE(desk.claim(3, pwm(1.0f)));
  desk.settle();
  EXPECT_EQ(desk.uno.pins[3].mode, PhFirmata::Pwm);
  EXPECT_EQ(desk.uno.pins[3].value, 255);
  desk.board.setDuty(3, 0.5f);
  desk.settle();
  EXPECT_EQ(desk.uno.pins[3].value, 128);
  EXPECT_FALSE(desk.board.setDuty(3, std::nanf("")));
}

// 50 Hz is a servo's signal, which the board makes itself from a width.
TEST(PhFirmataBoard, ASlowPwmIsAServo) {
  Desk desk;
  desk.start();
  ASSERT_TRUE(desk.claim(4, pwm(0.0f, 50)));
  desk.settle();
  EXPECT_EQ(desk.uno.pins[4].mode, PhFirmata::Output) << "no pulses yet";
  EXPECT_FALSE(desk.uno.pins[4].level);

  desk.board.setDuty(4, 1500e-6f * 50);
  desk.settle();
  EXPECT_EQ(desk.uno.pins[4].mode, PhFirmata::Servo);
  EXPECT_EQ(desk.uno.pins[4].value, 1500);
  EXPECT_EQ(desk.uno.pins[4].minPulse, 500);
  EXPECT_EQ(desk.uno.pins[4].maxPulse, 2500);

  // Below 544 Arduino's Servo takes degrees: 522 us are 2 of them.
  desk.board.setDuty(4, 522e-6f * 50);
  desk.settle();
  EXPECT_EQ(desk.uno.pins[4].value, 2);
  desk.board.setDuty(4, 500e-6f * 50);
  desk.settle();
  EXPECT_EQ(desk.uno.pins[4].value, 0);

  desk.board.setDuty(4, 0.0f);
  desk.settle();
  EXPECT_EQ(desk.uno.pins[4].mode, PhFirmata::Output);
}

TEST(PhFirmataBoard, RefusesWhatAPinCannotDo) {
  Desk desk;
  desk.start();
  EXPECT_FALSE(desk.claim(0, output()));
  EXPECT_FALSE(desk.claim(40, output()));
  EXPECT_FALSE(desk.claim(4, pwm(0.5f)));
  EXPECT_EQ(desk.why, "D4 has no PWM, only a servo's 50 Hz");
  EXPECT_FALSE(desk.claim(5, {.use = Use::Analog}));
  EXPECT_TRUE(desk.claim(5, output()));
  EXPECT_FALSE(desk.claim(5, input()));
  EXPECT_EQ(desk.why, "pin 5 is already in use");
}

// Claimed before the board is there, as a graph that loads does.
TEST(PhFirmataBoard, ClaimsMadeBeforeItIsThereAreCarriedOut) {
  Desk desk;
  ASSERT_TRUE(desk.claim(13, output(true)));
  ASSERT_TRUE(desk.claim(4, pwm(0.5f))); // which it cannot
  EXPECT_FALSE(desk.board.setLevel(13, true));
  desk.start();
  EXPECT_TRUE(desk.uno.pins[13].level);
  EXPECT_EQ(desk.board.trouble(desk.now),
            "D4 has no PWM, only a servo's 50 Hz");
  desk.board.release(4);
  EXPECT_EQ(desk.board.trouble(desk.now), "");
}

TEST(PhFirmataBoard, IsToldAgainWhenItStartsAgain) {
  Desk desk;
  desk.start();
  ASSERT_TRUE(desk.claim(13, output(true)));
  ASSERT_TRUE(desk.claim(3, pwm(1.0f)));
  ASSERT_TRUE(desk.claim(14, {.use = Use::Analog}));
  desk.pass(5s);
  const int set = desk.uno.modesSet;
  desk.pass(5s);
  EXPECT_EQ(desk.uno.modesSet, set) << "told again for nothing";

  desk.uno.reset(); // its button
  desk.uno.measure(0, 512);
  EXPECT_FALSE(desk.uno.pins[13].level);
  desk.settle();
  EXPECT_TRUE(desk.uno.pins[13].level);
  EXPECT_EQ(desk.uno.pins[3].value, 255);
  float voltage = 0.0f;
  ASSERT_TRUE(desk.board.voltage(14, voltage));
  EXPECT_NEAR(voltage, 0.5f, 1e-3f);
  EXPECT_EQ(desk.uno.interval, 20);
}

TEST(PhFirmataBoard, IsAskedWhetherItIsAlive) {
  Desk desk;
  desk.start();
  desk.pass(10s);
  EXPECT_LT(desk.now - desk.board.heardAt(), 3s);
}

TEST(PhFirmataBoard, WhatIsLetGoDrivesNothing) {
  Desk desk;
  desk.start();
  ASSERT_TRUE(desk.claim(13, output(true)));
  ASSERT_TRUE(desk.claim(3, pwm(1.0f)));
  ASSERT_TRUE(desk.claim(4, pwm(0.075f, 50)));
  desk.settle();
  desk.board.release(13);
  desk.settle();
  EXPECT_EQ(desk.uno.pins[13].mode, PhFirmata::Input);
  EXPECT_EQ(desk.uno.pins[3].mode, PhFirmata::Pwm);

  desk.uno.hear(desk.board.end());
  EXPECT_EQ(desk.uno.pins[3].mode, PhFirmata::Input);
  EXPECT_EQ(desk.uno.pins[4].mode, PhFirmata::Input);
}

TEST(PhFirmataBoard, OneI2cBusAndItsPins) {
  Desk desk;
  desk.start();
  std::string why;
  ASSERT_TRUE(desk.claim(18, input()));
  EXPECT_FALSE(desk.board.claimI2c(why));
  desk.board.release(18);
  ASSERT_TRUE(desk.board.claimI2c(why));
  EXPECT_FALSE(desk.board.claimI2c(why));
  EXPECT_FALSE(desk.claim(19, input()));
  desk.board.releaseI2c();
  EXPECT_TRUE(desk.claim(19, input()));
}

// ── The device ───────────────────────────────────────────────────────────

namespace {

// The Uno on a lead.
class Lead {
public:
  std::mutex mutex;
  Uno uno;
  bool plugged = true;
  int opened = 0;
  int baud = 0;

  PhFirmataBoardResource::Opener opener() {
    return [this](const std::string &,
                  int rate) -> std::unique_ptr<PhFirmataBoardResource::Port> {
      std::lock_guard lock(mutex);
      if (!plugged)
        return nullptr;
      ++opened;
      baud = rate;
      uno.said();
      uno.reset();
      return std::make_unique<Port>(*this);
    };
  }

  template <typename T> T with(const std::function<T(Uno &)> &of) {
    std::lock_guard lock(mutex);
    return of(uno);
  }
  Uno::Pin pin(int number) {
    std::lock_guard lock(mutex);
    return uno.pins[number];
  }
  void plug(bool in) {
    std::lock_guard lock(mutex);
    plugged = in;
  }

private:
  class Port final : public PhFirmataBoardResource::Port {
  public:
    explicit Port(Lead &lead) : _lead(lead) {}
    bool write(const std::string &bytes) override {
      std::lock_guard lock(_lead.mutex);
      if (!_lead.plugged)
        return false;
      _lead.uno.hear(bytes);
      return true;
    }
    bool read(std::string &bytes, std::chrono::milliseconds most) override {
      for (const auto end = Clock::now() + most;;) {
        {
          std::lock_guard lock(_lead.mutex);
          if (!_lead.plugged)
            return false;
          bytes = _lead.uno.said();
        }
        if (!bytes.empty() || Clock::now() >= end)
          return true;
        std::this_thread::sleep_for(1ms);
      }
    }

  private:
    Lead &_lead;
  };
};

struct Bench {
  Lead lead;
  std::shared_ptr<PhFirmataBoardResource> device =
      std::make_shared<PhFirmataBoardResource>();
  std::shared_ptr<PhPinAccess> pins;

  Bench() {
    device->setOpener(lead.opener());
    device->setPort("COM9");
    pins = device->findService<PhPinAccess>();
  }
  ~Bench() {
    while (device->isEnabled())
      device->disable();
  }
  bool runs() {
    return eventually([&] { return device->isStreaming(); });
  }
};

} // namespace

TEST(PhFirmataBoardResource, IsAPinHeader) {
  Bench bench;
  bench.device->enable();
  // At once, as nodes do when their graph starts.
  ASSERT_TRUE(bench.pins->acquireGpio(13, {.initialLevel = true}));
  ASSERT_TRUE(bench.pins->acquireAnalog(14));
  ASSERT_TRUE(bench.runs());
  EXPECT_EQ(bench.lead.baud, 57600);
  EXPECT_TRUE(eventually([&] { return bench.lead.pin(13).level; }));
  EXPECT_TRUE(eventually([&] {
    return bench.device->status().message == "StandardFirmata 2.5 on COM9";
  })) << bench.device->status().message;
  EXPECT_NE(bench.device->pinOptions().find("3\tD3 (PWM)"), std::string::npos);

  bench.lead.with<void>([](Uno &uno) { uno.measure(0, 1023); });
  EXPECT_TRUE(eventually([&] {
    float level = 0.0f;
    return bench.pins->readAnalog(14, level) && level == 1.0f;
  }));

  // Not in use: nothing is left driving a pin.
  bench.device->disable();
  EXPECT_EQ(bench.lead.pin(13).mode, PhFirmata::Input);
  EXPECT_FALSE(bench.device->isStreaming());
}

TEST(PhFirmataBoardResource, GoesOnWhenItIsPluggedInAgain) {
  Bench bench;
  bench.device->enable();
  ASSERT_TRUE(bench.pins->acquireGpio(13, {.initialLevel = true}));
  ASSERT_TRUE(eventually([&] { return bench.lead.pin(13).level; }));
  bench.lead.plug(false);
  EXPECT_TRUE(eventually([&] { return !bench.device->isStreaming(); }));
  EXPECT_TRUE(eventually([&] {
    return bench.device->status().message.find("Cannot open") !=
           std::string::npos;
  }));
  bench.pins->writeGpio(13, false);
  bench.pins->writeGpio(13, true);
  bench.lead.plug(true);
  EXPECT_TRUE(bench.runs());
  EXPECT_TRUE(eventually([&] { return bench.lead.pin(13).level; }));
}

TEST(PhFirmataBoardResource, SaysWhichPinCannot) {
  Bench bench;
  bench.device->enable();
  ASSERT_TRUE(bench.pins->acquirePwm(4, {.frequencyHz = 1000}));
  EXPECT_TRUE(eventually([&] {
    return bench.device->status().message.find("D4 has no PWM") !=
           std::string::npos;
  }));
  EXPECT_FALSE(bench.pins->acquireGpio(
      5, {.direction = PhPinDirection::Input, .pull = PhPinPull::Down}));
}

TEST(PhFirmataBoardResource, SpeaksI2c) {
  Bench bench;
  bench.device->enable();
  ASSERT_TRUE(bench.pins->acquireI2c({.bus = 1, .address = 0x68}));
  std::string read;
  EXPECT_FALSE(bench.pins->i2cTransfer(1, 0x68, "\x01", read, 2));
  ASSERT_TRUE(bench.runs());
  bench.lead.with<void>([](Uno &uno) { uno.i2c[0x68] = "\x10\xFF\x80\x7F"; });

  ASSERT_TRUE(bench.pins->i2cTransfer(1, 0x68, "\x01", read, 2));
  EXPECT_EQ(read, "\xFF\x80");
  ASSERT_TRUE(bench.pins->i2cTransfer(1, 0x68, "", read, 1));
  EXPECT_EQ(read, "\x10");
  ASSERT_TRUE(bench.pins->i2cTransfer(1, 0x68, "\x02\xFE", read, 0));
  EXPECT_TRUE(eventually([&] {
    return bench.lead.with<bool>([](Uno &uno) {
      return uno.i2cWritten == std::vector<std::string>{"\x68\x02\xFE"};
    });
  }));

  // One that is not there gives fewer bytes than asked; a board that hangs,
  // none at all.
  EXPECT_FALSE(bench.pins->i2cTransfer(1, 0x20, "\x01", read, 2));
  bench.lead.with<void>([](Uno &uno) { uno.answersI2c = false; });
  EXPECT_FALSE(bench.pins->i2cTransfer(1, 0x68, "\x01", read, 2));
  EXPECT_FALSE(bench.pins->i2cTransfer(1, 0x68, std::string(31, 'x'), read, 0));
}

// The engine's own servo on a pin of it, as on any other header.
TEST(PhFirmataBoardResource, TurnsAServo) {
  Bench bench;
  auto servo = std::make_shared<PhServoResource>();
  servo->setHeader(std::shared_ptr<PhSensorSourceResource>(bench.device));
  servo->setPin(9);
  bench.device->enable();
  servo->enable();
  ASSERT_TRUE(bench.runs());
  EXPECT_NE(bench.lead.pin(9).mode, PhFirmata::Servo) << "it would jump";
  servo->actuator()->command(0.0f);
  EXPECT_TRUE(eventually([&] {
    const auto pin = bench.lead.pin(9);
    return pin.mode == PhFirmata::Servo && pin.value == 1500;
  }));
  servo->disable();
  EXPECT_TRUE(
      eventually([&] { return bench.lead.pin(9).mode == PhFirmata::Input; }));
}
