#include "PhDmxUsbPro.hpp"

#include "PhDmxInputResource.hpp"
#include "PhDmxOutputResource.hpp"

#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// No interface is needed: messages are held against ENTTEC's document byte by
// byte, and a device talks to one made here.
namespace {

using namespace std::chrono_literals;
using namespace std::string_literals;
using Clock = std::chrono::steady_clock;
using PhDmxUsbPro::Message;

// An interface, as far as its lead goes.
class Widget {
public:
  PhDmxUsbPro::Opener opener() {
    return
        [this](const std::string &path) -> std::unique_ptr<PhDmxUsbPro::Port> {
          std::lock_guard lock(_mutex);
          lastPath = path;
          if (!_plugged)
            return nullptr;
          ++_opened;
          return std::make_unique<Port>(*this);
        };
  }

  void plug(bool in) {
    std::lock_guard lock(_mutex);
    _plugged = in;
  }
  void answers(bool does) {
    std::lock_guard lock(_mutex);
    _answers = does;
  }
  int opened() {
    std::lock_guard lock(_mutex);
    return _opened;
  }
  void say(const std::string &bytes) {
    std::lock_guard lock(_mutex);
    _said += bytes;
  }
  std::vector<Message> heard() {
    std::lock_guard lock(_mutex);
    return _heard;
  }
  // The start code and the levels it puts out, as it was last told.
  std::string output() {
    std::string data;
    for (const Message &message : heard())
      if (message.label == PhDmxUsbPro::Send)
        data = message.data;
    return data;
  }
  int channel(size_t address) {
    const std::string data = output();
    return data.size() == 513 ? static_cast<uint8_t>(data[address]) : -1;
  }

  std::string lastPath;

private:
  class Port final : public PhDmxUsbPro::Port {
  public:
    explicit Port(Widget &widget) : _widget(widget) {}
    bool write(const std::string &bytes) override {
      std::lock_guard lock(_widget._mutex);
      if (!_widget._plugged)
        return false;
      for (Message &message : _reader.feed(bytes)) {
        if (message.label == PhDmxUsbPro::Parameters && _widget._answers)
          _widget._said += PhDmxUsbPro::message(PhDmxUsbPro::Parameters,
                                                "\x04\x01\x09\x01\x28");
        _widget._heard.push_back(std::move(message));
      }
      return true;
    }
    bool read(std::string &bytes, std::chrono::milliseconds most) override {
      for (const auto end = Clock::now() + most;;) {
        {
          std::lock_guard lock(_widget._mutex);
          if (!_widget._plugged)
            return false;
          bytes = std::exchange(_widget._said, {});
        }
        if (!bytes.empty() || Clock::now() >= end)
          return true;
        std::this_thread::sleep_for(1ms);
      }
    }

  private:
    Widget &_widget;
    PhDmxUsbPro::Reader _reader;
  };

  std::mutex _mutex;
  bool _plugged = true;
  bool _answers = true;
  int _opened = 0;
  std::string _said;
  std::vector<Message> _heard;
};

bool eventually(const std::function<bool()> &is,
                std::chrono::milliseconds most = 5s) {
  for (const auto end = Clock::now() + most; Clock::now() < end;) {
    if (is())
      return true;
    std::this_thread::sleep_for(2ms);
  }
  return is();
}

std::string frame(const std::string &levels, char status = 0, char code = 0) {
  return PhDmxUsbPro::message(PhDmxUsbPro::Received,
                              std::string{status, code} + levels);
}

} // namespace

TEST(PhDmxUsbPro, MessagesAreAsWritten) {
  EXPECT_EQ(PhDmxUsbPro::askParameters(), "\x7E\x03\x02\x00\x00\x00\xE7"s);
  EXPECT_EQ(PhDmxUsbPro::listen(), "\x7E\x08\x01\x00\x00\xE7"s);
  PhDmxUniverse levels{};
  levels[0] = 1;
  levels[511] = 0xE7;
  const std::string sent = PhDmxUsbPro::send(levels);
  ASSERT_EQ(sent.size(), 518u);
  EXPECT_EQ(sent.substr(0, 6), "\x7E\x06\x01\x02\x00\x01"s); // 513, code, 1
  EXPECT_EQ(sent.substr(516), "\xE7\xE7"s);
}

TEST(PhDmxUsbPro, MessagesAreFoundInAnyPieces) {
  // Noise, one with starts and ends in it, one that claims too much, one cut
  // short by another.
  const std::string bytes = "\x00\x7E\x05\xFF\xFF"s + frame("\x7E\xE7\x7E") +
                            "junk" + "\x7E\x05\x04\x00\x01"s + frame("\x02") +
                            frame("\x03");
  for (size_t piece = 1; piece <= bytes.size(); ++piece) {
    PhDmxUsbPro::Reader reader;
    std::vector<Message> all;
    for (size_t at = 0; at < bytes.size(); at += piece)
      for (const Message &message : reader.feed(bytes.substr(at, piece)))
        all.push_back(message);
    ASSERT_EQ(all.size(), 3u) << piece;
    EXPECT_EQ(all[0].label, 5);
    EXPECT_EQ(all[0].data, "\x00\x00\x7E\xE7\x7E"s);
    EXPECT_EQ(all[1].data, "\x00\x00\x02"s);
    EXPECT_EQ(all[2].data, "\x00\x00\x03"s);
  }
}

TEST(PhDmxUsbPro, OnlyWholeLevelsAreTaken) {
  const auto read = [](const std::string &data, int label = 5) {
    return PhDmxUsbPro::received({label, data});
  };
  const auto packet = read("\x00\x00\x0A\xFF"s);
  ASSERT_TRUE(packet);
  EXPECT_EQ(packet->count, 2);
  EXPECT_EQ(packet->levels[1], 255);
  EXPECT_EQ(packet->levels[2], 0);
  EXPECT_TRUE(read("\x00\x00"s)) << "a frame of no channels is one";
  EXPECT_FALSE(read("\x00"s));
  EXPECT_FALSE(read("\x01\x00\x0A"s)) << "damaged";
  EXPECT_FALSE(read("\x00\xCC\x0A"s)) << "RDM";
  EXPECT_FALSE(read("\x00\x00\x0A"s, 3));
  EXPECT_EQ(read(std::string(600, '\0'))->count, 512);
}

// ── Out of it ──────────────────────────────────────────────────────────────

class DmxUsbOutput : public ::testing::Test {
protected:
  DmxUsbOutput() {
    output.setProtocol(PhDmxProtocol::UsbPro);
    output.setUsbOpener(widget.opener());
    output.setSerialPort("COM7");
    output.setFixtures("1.1 Spot: Dimmer Pan:16=0.5\n");
  }
  std::string said() const { return output.status().message; }

  Widget widget;
  PhDmxOutputResource output;
};

TEST_F(DmxUsbOutput, SendsItsUniverse) {
  output.enable();
  ASSERT_TRUE(eventually([&] { return widget.channel(2) == 128; })) << said();
  EXPECT_EQ(widget.lastPath, "COM7");
  EXPECT_EQ(widget.output()[0], 0);
  output.commandActuator("Spot/Dimmer", 1.0f);
  EXPECT_TRUE(eventually([&] { return widget.channel(1) == 255; }));
  EXPECT_TRUE(eventually([&] {
    return said() == "Sending universe 1 to the DMX USB Pro on COM7.";
  })) << said();

  // A second one has no way out, and is said to have none.
  output.setFixtures("1.1 Spot: Dimmer\n2.1 Back: Dimmer=1\n");
  EXPECT_TRUE(eventually([&] {
    return said().find("universe 2 is not sent") != std::string::npos;
  })) << said();
  output.setUniverse(2);
  EXPECT_TRUE(eventually([&] { return widget.channel(1) == 255; }));
  EXPECT_EQ(widget.opened(), 1);
  for (const Message &message : widget.heard())
    EXPECT_TRUE(message.label == PhDmxUsbPro::Send ||
                message.label == PhDmxUsbPro::Parameters)
        << message.label << " would stop the output";
  output.disable();
  EXPECT_EQ(widget.channel(1), 255) << "idle";
}

// It goes on by itself, so what it had must not stay.
TEST_F(DmxUsbOutput, AUniverseThatIsEmptiedGoesDark) {
  output.setFixtures("");
  output.setChannel(1, 5, 1.0f);
  output.enable();
  ASSERT_TRUE(eventually([&] { return widget.channel(5) == 255; })) << said();
  output.clearChannels();
  EXPECT_TRUE(eventually([&] { return widget.channel(5) == 0; }));
  output.disable();
}

TEST_F(DmxUsbOutput, StoppedItIsIdle) {
  output.commandActuator("Spot/Dimmer", 1.0f);
  output.enable();
  ASSERT_TRUE(eventually([&] { return widget.channel(1) == 255; })) << said();
  output.disable();
  EXPECT_EQ(widget.channel(1), 0);
  EXPECT_EQ(widget.channel(2), 128);
}

TEST_F(DmxUsbOutput, PulledOutItWaitsToBeBack) {
  output.enable();
  ASSERT_TRUE(eventually([&] { return widget.opened() == 1; }));
  widget.plug(false);
  EXPECT_TRUE(eventually([&] {
    return said().find("Cannot open serial port COM7") != std::string::npos;
  })) << said();
  EXPECT_FALSE(output.isStreaming());
  widget.plug(true);
  EXPECT_TRUE(eventually([&] { return widget.opened() == 2; }));
  EXPECT_TRUE(eventually([&] { return output.isStreaming(); }));
  output.disable();
}

TEST_F(DmxUsbOutput, SomethingElseOnThePortIsSaid) {
  widget.answers(false);
  output.enable();
  EXPECT_TRUE(eventually([&] {
    return said().find("Nothing on COM7 answers") != std::string::npos;
  })) << said();
  EXPECT_EQ(output.status().severity, PhSeverity::Warning);
  output.disable();
}

TEST_F(DmxUsbOutput, APortHasToBeChosen) {
  output.setSerialPort("");
  output.enable();
  EXPECT_TRUE(eventually([&] {
    return said() == "Choose the serial port the DMX USB Pro is on.";
  })) << said();
  EXPECT_EQ(widget.opened(), 0);
  output.disable();
}

// ── Into it ────────────────────────────────────────────────────────────────

class DmxUsbInput : public ::testing::Test {
protected:
  DmxUsbInput() {
    input.setProtocol(PhDmxProtocol::UsbPro);
    input.setUsbOpener(widget.opener());
    input.setSerialPort("COM7");
  }
  std::string said() const { return input.status().message; }
  bool reads(int universe, int address, int level) {
    return eventually([&] {
      return std::lround(input.channel(universe, address) * 255.0f) == level;
    });
  }

  Widget widget;
  PhDmxInputResource input;
};

TEST_F(DmxUsbInput, HearsAConsole) {
  input.enable();
  ASSERT_TRUE(eventually([&] {
    const auto heard = widget.heard();
    return !heard.empty() && heard.back().label == PhDmxUsbPro::ReceiveMode;
  })) << said();
  EXPECT_TRUE(eventually([&] {
    return said().find("nothing heard yet") != std::string::npos;
  })) << said();
  EXPECT_FALSE(input.isStreaming());
  widget.say(frame("\x0A\x14"));
  EXPECT_TRUE(reads(1, 2, 20));
  EXPECT_TRUE(eventually([&] { return input.isStreaming(); }));
  EXPECT_TRUE(eventually([&] {
    return said() == "Receiving 1 of 1 universes from the DMX USB Pro on COM7.";
  })) << said();
  // The damaged one is not shown.
  widget.say(frame("\x63", 1) + frame("\x0B\x15"));
  EXPECT_TRUE(reads(1, 2, 21));
  EXPECT_TRUE(reads(1, 1, 11));

  // The console is switched off.
  EXPECT_TRUE(eventually([&] { return !input.isStreaming(); }));
  EXPECT_TRUE(eventually([&] {
    return said().find("no longer sent: held") != std::string::npos;
  })) << said();
  EXPECT_TRUE(reads(1, 1, 11));
  input.disable();
}

TEST_F(DmxUsbInput, HearsOneUniverse) {
  input.setUniverses("3, 4");
  input.enable();
  EXPECT_TRUE(eventually([&] {
    return said().find("one universe") != std::string::npos;
  })) << said();
  EXPECT_EQ(widget.opened(), 0);
  input.setUniverses("3");
  widget.say(frame("\x0A"));
  EXPECT_TRUE(reads(3, 1, 10)) << said();
  input.disable();
}
