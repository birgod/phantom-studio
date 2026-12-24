#include "PhEngine.hpp"
#include "device/hid/PhHidReport.hpp"
#include "device/sensor/PhValues.hpp"
#include "resource/device/PhHidDeviceResource.hpp"

#include <algorithm>
#include <chrono>
#include <deque>
#include <functional>
#include <mutex>
#include <random>
#include <thread>

#include <gtest/gtest.h>

namespace {

using Bytes = std::vector<uint8_t>;
using Names = std::vector<std::string>;

double valueOf(const PhHidReport &report, const std::string &name) {
  const auto at = std::ranges::find(report.names(), name);
  return at == report.names().end()
             ? -999.0
             : report
                   .values()[static_cast<size_t>(at - report.names().begin())];
}

// Two sticks from -127 to 127, a throttle from 0 to 255, a hat, three buttons
// and what fills up the byte.
const Bytes kJoystick = {
    0x05, 0x01, 0x09, 0x04, 0xA1, 0x01,             // Desktop, Joystick {
    0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, 0x95, 0x02, // -127..127, 2 x 8
    0x09, 0x30, 0x09, 0x31, 0x81, 0x02,             // X, Y
    0x05, 0x02, 0x09, 0xBB, 0x15, 0x00, 0x26, 0xFF, // Throttle, 0..255
    0x00, 0x95, 0x01, 0x81, 0x02,                   //
    0x05, 0x01, 0x09, 0x39, 0x25, 0x07, 0x75, 0x04, // Hat, 0..7 in 4
    0x81, 0x42,                                     // with a rest
    0x05, 0x09, 0x19, 0x01, 0x29, 0x03, 0x25, 0x01, // Buttons 1 to 3
    0x75, 0x01, 0x95, 0x03, 0x81, 0x02,             //
    0x95, 0x01, 0x81, 0x03,                         // one bit of nothing
    0xC0};

// Its reports numbered: a jog wheel that says how far it went and a ring, and
// in the second the media keys that are held, two at most.
const Bytes kJog = {
    0x05, 0x01, 0x09, 0x08, 0xA1, 0x01, 0x85, 0x01, // {, report 1
    0x09, 0x38, 0x15, 0x81, 0x25, 0x7F, 0x75, 0x08, // wheel, relative
    0x95, 0x01, 0x81, 0x06,                         //
    0x09, 0x36, 0x09, 0x36, 0x16, 0x00, 0x80, 0x26, // two sliders of 16
    0xFF, 0x7F, 0x75, 0x10, 0x95, 0x02, 0x81, 0x02, //
    0x85, 0x02, 0x05, 0x0C, 0x15, 0x00, 0x26, 0xFF, // report 2, Consumer
    0x03, 0x19, 0x00, 0x2A, 0xFF, 0x03, 0x75, 0x10, // any of 1024
    0x95, 0x02, 0x81, 0x00,                         //
    0xC0};

struct Plug {
  std::mutex mutex;
  std::deque<Bytes> reports;
  bool isGone = false;
  int opened = 0;
  Bytes descriptor = kJoystick;
  void send(Bytes report) {
    const std::lock_guard<std::mutex> lock(mutex);
    reports.push_back(std::move(report));
  }
};

class FakeLink final : public PhHidAccess::Link {
public:
  explicit FakeLink(std::shared_ptr<Plug> plug) : _plug(std::move(plug)) {}
  std::string name() const override { return "Fake Stick"; }
  Bytes descriptor() override { return _plug->descriptor; }
  int read(std::span<uint8_t> out, std::chrono::milliseconds timeout) override {
    {
      const std::lock_guard<std::mutex> lock(_plug->mutex);
      if (_plug->isGone)
        return -1;
      if (!_plug->reports.empty()) {
        const Bytes report = std::move(_plug->reports.front());
        _plug->reports.pop_front();
        std::ranges::copy(report, out.begin());
        return static_cast<int>(report.size());
      }
    }
    std::this_thread::sleep_for(
        std::min(timeout, std::chrono::milliseconds(2)));
    return 0;
  }

private:
  std::shared_ptr<Plug> _plug;
};

class FakeStick final : public PhHidDeviceResource {
public:
  std::shared_ptr<Plug> plug = std::make_shared<Plug>();
  ~FakeStick() override { stopDriver(); }

protected:
  std::unique_ptr<PhHidAccess::Link> openLink(const std::string &,
                                              std::string &why) override {
    const std::lock_guard<std::mutex> lock(plug->mutex);
    if (plug->isGone) {
      why = "The device is not plugged in.";
      return nullptr;
    }
    ++plug->opened;
    return std::make_unique<FakeLink>(plug);
  }
  std::chrono::milliseconds retryInterval() const override {
    return std::chrono::milliseconds(5);
  }
};

bool waitFor(const std::function<bool()> &done) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < until) {
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  return done();
}

class PhHidDevice : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() { _ready = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed";
  }
};

bool PhHidDevice::_ready = false;

} // namespace

TEST(PhHidReport, NamesAndScalesWhatTheDeviceDescribes) {
  PhHidReport report(kJoystick);
  EXPECT_EQ(report.names(), (Names{"x", "y", "throttle", "hat", "button1",
                                   "button2", "button3"}));
  // Left all the way, up a bit, half throttle, hat to the right, button 2.
  EXPECT_TRUE(report.take(Bytes{0x81, 0x40, 0x80, 0x22}, true));
  EXPECT_DOUBLE_EQ(valueOf(report, "x"), -1.0);
  EXPECT_NEAR(valueOf(report, "y"), 0.504, 0.001);
  EXPECT_NEAR(valueOf(report, "throttle"), 0.502, 0.001);
  EXPECT_DOUBLE_EQ(valueOf(report, "hat"), 90.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "button1"), 0.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "button2"), 1.0);
  EXPECT_FALSE(report.take(Bytes{0x81, 0x40, 0x80, 0x22}, true)) << "the same";
  // At rest the hat is out of its range.
  EXPECT_TRUE(report.take(Bytes{0x00, 0x00, 0x00, 0x08}, true));
  EXPECT_DOUBLE_EQ(valueOf(report, "x"), 0.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "hat"), -1.0);
  // As it counts.
  EXPECT_TRUE(report.take(Bytes{0x81, 0x40, 0xFF, 0x02}, false));
  EXPECT_DOUBLE_EQ(valueOf(report, "x"), -127.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "throttle"), 255.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "hat"), 2.0);
  // One that was cut short says what it says.
  EXPECT_TRUE(report.take(Bytes{0x7F}, true));
  EXPECT_DOUBLE_EQ(valueOf(report, "x"), 1.0);
}

TEST(PhHidReport, AddsUpAWheelAndListsWhatIsHeld) {
  PhHidReport report(kJog);
  EXPECT_EQ(report.names(), (Names{"wheel", "slider", "slider2"}));
  EXPECT_TRUE(report.take(Bytes{1, 3, 0x00, 0x80, 0xFF, 0x7F}, true));
  EXPECT_TRUE(report.take(Bytes{1, 0xFE, 0x00, 0x80, 0xFF, 0x7F}, true));
  EXPECT_DOUBLE_EQ(valueOf(report, "wheel"), 1.0) << "3 on, 2 back";
  EXPECT_DOUBLE_EQ(valueOf(report, "slider"), -1.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "slider2"), 1.0);

  EXPECT_FALSE(report.take(Bytes{2, 0, 0, 0, 0}, true)) << "none is held";
  EXPECT_TRUE(report.take(Bytes{2, 0xE9, 0, 0xCD, 0}, true));
  EXPECT_EQ(report.names(),
            (Names{"wheel", "slider", "slider2", "volumeUp", "playPause"}));
  EXPECT_TRUE(report.take(Bytes{2, 0xCD, 0, 0, 0}, true));
  EXPECT_DOUBLE_EQ(valueOf(report, "volumeUp"), 0.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "playPause"), 1.0);
  EXPECT_DOUBLE_EQ(valueOf(report, "wheel"), 1.0) << "not of this report";
  EXPECT_FALSE(report.take(Bytes{7, 1, 2, 3}, true)) << "of no such number";
  EXPECT_FALSE(report.take(Bytes{}, true));
}

TEST(PhHidReport, LeavesOutWhatIsTyped) {
  // A keyboard: eight shift keys and six that are held.
  const Bytes keyboard = {0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x05, 0x07, 0x19,
                          0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, 0x75, 0x01,
                          0x95, 0x08, 0x81, 0x02, 0x95, 0x01, 0x75, 0x08, 0x81,
                          0x01, 0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65,
                          0x19, 0x00, 0x29, 0x65, 0x81, 0x00, 0xC0};
  PhHidReport report(keyboard);
  EXPECT_FALSE(report.take(Bytes{2, 0, 4, 5, 0, 0, 0, 0}, true));
  EXPECT_TRUE(report.names().empty());
}

TEST(PhHidReport, ReadsAMakersOwnAndOneThatSaysNothing) {
  // 4 bytes of one usage of a maker's own.
  PhHidReport own(Bytes{0x06, 0x00, 0xFF, 0x09, 0x01, 0xA1, 0x01,
                        0x09, 0x01, 0x15, 0x00, 0x26, 0xFF, 0x00,
                        0x75, 0x08, 0x95, 0x04, 0x81, 0x02, 0xC0});
  EXPECT_EQ(own.names(), (Names{"data", "data2", "data3", "data4"}));
  EXPECT_TRUE(own.take(Bytes{0, 51, 255, 1}, true));
  EXPECT_DOUBLE_EQ(valueOf(own, "data2"), 0.2);

  PhHidReport none;
  EXPECT_TRUE(none.take(Bytes{7, 255}, false));
  EXPECT_EQ(none.names(), (Names{"byte1", "byte2"}));
  EXPECT_DOUBLE_EQ(valueOf(none, "byte2"), 255.0);
}

// A description is what somebody plugged in: nothing in it may do harm.
TEST(PhHidReport, StandsWhateverItIsGiven) {
  std::mt19937 random(5);
  for (int i = 0; i < 3000; ++i) {
    Bytes descriptor = i % 2 ? kJog : kJoystick;
    for (int k = 0; k < 1 + i % 6; ++k)
      descriptor[random() % descriptor.size()] = uint8_t(random());
    descriptor.resize(descriptor.size() - random() % 8);
    PhHidReport report(descriptor);
    for (int k = 0; k < 4; ++k) {
      Bytes bytes(random() % 12);
      for (uint8_t &byte : bytes)
        byte = uint8_t(random());
      report.take(bytes, k % 2);
    }
    EXPECT_LE(report.names().size(), 512u);
    EXPECT_EQ(report.names().size(), report.values().size());
  }
}

TEST(PhHidAccess, FindsTheSameDeviceOnAnotherComputer) {
  using PhHidAccess::Info;
  const std::vector<Info> all = {{"046d:c62b/0001.0008", "Mouse", "a"},
                                 {"0b33:0020/000c.0001#1", "Jog", "b"},
                                 {"0b33:0020/000c.0001#2", "Jog", "c"},
                                 {"0000:0000/000c.0001", "Headset", "d"}};
  const auto pathOf = [&](const char *id) {
    const Info *found = PhHidAccess::find(all, id);
    return found ? found->path : std::string("none");
  };
  EXPECT_EQ(pathOf("046d:c62b/0001.0008"), "a");
  EXPECT_EQ(pathOf("046d:c62b/ff00.0001"), "a") << "listed as another part";
  EXPECT_EQ(pathOf("046d:c62b/0001.0008#77"), "a") << "alone, it has no number";
  EXPECT_EQ(pathOf("0b33:0020/000c.0001#2"), "c");
  EXPECT_EQ(pathOf("0b33:0020/000c.0001"), "b");
  EXPECT_EQ(pathOf("0b33:0020/000c.0001#3"), "none") << "not one of the others";
  EXPECT_EQ(pathOf("1111:2222/0001.0004"), "none");
  EXPECT_EQ(pathOf(""), "none");
  EXPECT_EQ(pathOf("0000:0000/000c.0001"), "d");
  EXPECT_EQ(pathOf("0000:0000/ff00.0048"), "none") << "another without numbers";
}

TEST_F(PhHidDevice, TellsWhatChangedAndComesBack) {
  FakeStick stick;
  stick.enable();
  EXPECT_TRUE(waitFor([&] {
    return stick.status().message == "Choose the device.";
  })) << stick.status().message;
  stick.setDevice("1234:5678/0001.0004");
  EXPECT_TRUE(waitFor([&] { return !stick.valueNames().empty(); }));
  EXPECT_EQ(stick.valueNames(),
            "x, y, throttle, hat, button1, button2, button3");
  const auto sensor = stick.find<PhValuesSensor>();
  EXPECT_EQ(sensor->latest(), nullptr) << "it has told nothing yet";

  stick.plug->send({0x7F, 0x00, 0x00, 0x18});
  ASSERT_TRUE(waitFor([&] { return sensor->latest() != nullptr; }));
  const auto frame = sensor->latest();
  EXPECT_EQ(frame->names.size(), 7u);
  EXPECT_DOUBLE_EQ(frame->values[0], 1.0);
  EXPECT_DOUBLE_EQ(frame->values[4], 1.0);
  EXPECT_GT(frame->stamp.hostTimeNs, 0);
  EXPECT_TRUE(
      waitFor([&] { return stick.status().severity == PhSeverity::Ok; }));
  // The same again is no news.
  stick.plug->send({0x7F, 0x00, 0x00, 0x18});
  stick.plug->send({0x7F, 0x00, 0x00, 0x08});
  ASSERT_TRUE(waitFor([&] { return sensor->latest()->values[4] == 0.0; }));
  uint64_t none = 0;
  EXPECT_EQ(sensor->since(none).size(), 2u);

  {
    const std::lock_guard<std::mutex> lock(stick.plug->mutex);
    stick.plug->isGone = true;
  }
  EXPECT_TRUE(waitFor([&] { return !stick.isStreaming(); }));
  {
    const std::lock_guard<std::mutex> lock(stick.plug->mutex);
    stick.plug->isGone = false;
  }
  EXPECT_TRUE(waitFor([&] {
    const std::lock_guard<std::mutex> lock(stick.plug->mutex);
    return stick.plug->opened == 2;
  }));
  stick.disable();
}

// Whatever this computer has: listed, without a keyboard's typing.
TEST_F(PhHidDevice, ListsWhatIsPluggedIn) {
  PhHidDeviceResource device;
  EXPECT_TRUE(device.deviceOptions().starts_with("\tNone"));
  for (const auto &info : PhHidAccess::list()) {
    EXPECT_FALSE(info.name.empty());
    EXPECT_FALSE(info.path.empty());
    EXPECT_EQ(info.id.find("/0001.0006"), std::string::npos) << info.name;
  }
  device.setDevice("1111:2222/0001.0004");
  EXPECT_NE(device.deviceOptions().find("Not plugged in"), std::string::npos);
}
