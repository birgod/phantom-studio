#include <PhDeviceResource.hpp>
#include <PhFrameStamp.hpp>
#include <PhGraphPort.hpp>
#include <PhSensorNodes.hpp>
#include <PhSensors.hpp>
#include <PhTimecodeNodes.hpp>
#include <gtest/gtest.h>
#include <memory>

// Reading a timecode between its frames, and the events at a timecode.
namespace {

constexpr int64_t kSecond = 1'000'000'000;

class Clock : public PhDeviceResource {
public:
  std::shared_ptr<PhTimecodeSensor> sensor =
      std::make_shared<PhTimecodeSensor>("Timecode", 64);
  Clock() { setSensors({sensor}); }

  // The code is on `label` (25 fps) as of `timeNs`.
  void at(int64_t label, int64_t timeNs, double speed = 1.0,
          bool running = true) {
    PhTimecodeFrame frame;
    frame.stamp.hostTimeNs = timeNs;
    frame.timecode = PhTimecode::fromFrameNumber(label, PhFrameRate::Fps_25);
    frame.speed = speed;
    frame.running = running;
    sensor->publish(frame);
  }
  // On `label` now.
  void now(int64_t label) { at(label, PhFrameStamp::now()); }
};

int64_t hour() {
  return PhTimecode(1, 0, 0, 0, PhFrameRate::Fps_25).toFrameNumber();
}

uint64_t pulses(PhGraphNode &node, const char *name) {
  return node.findOutput(name)->revision();
}

} // namespace

TEST(PhTimecodeAt, CountsOnBetweenFramesAndStopsWithTheCode) {
  Clock clock;
  const int64_t t0 = 100 * kSecond;
  EXPECT_FALSE(phTimecodeAt(*clock.sensor, t0));
  clock.at(hour(), t0);
  auto at = phTimecodeAt(*clock.sensor, t0 + kSecond / 2);
  ASSERT_TRUE(at);
  EXPECT_NEAR(at->frames, hour() + 12.5, 1e-6);
  EXPECT_EQ(at->frame.timecode.toString(), "01:00:00:12");

  // Half speed, backwards.
  clock.at(hour() + 100, t0 + kSecond, -0.5);
  at = phTimecodeAt(*clock.sensor, t0 + 2 * kSecond);
  EXPECT_NEAR(at->frames, hour() + 100 - 12.5, 1e-6);
  // An instant between two kept samples is read from the earlier one.
  at = phTimecodeAt(*clock.sensor, t0 + kSecond / 10 * 9);
  EXPECT_NEAR(at->frames, hour() + 22.5, 1e-6);

  clock.at(hour() + 200, t0 + 3 * kSecond, 0.0, false);
  at = phTimecodeAt(*clock.sensor, t0 + 10 * kSecond);
  EXPECT_DOUBLE_EQ(at->frames, static_cast<double>(hour() + 200));
  EXPECT_FALSE(at->frame.running);
}

TEST(PhTimecodeNodes, ASensorNodeShowsTheClock) {
  auto clock = std::make_shared<Clock>();
  PhTimecodeSensorNode node;
  node.setDevice(PhRef<PhDeviceResource>(clock));
  node.process();
  EXPECT_EQ(node.findOutput("timecode")->value().toString(), "");

  clock->now(hour() + 30);
  node.process();
  EXPECT_EQ(node.findOutput("timecode")->value().toString(), "01:00:01:05");
  EXPECT_DOUBLE_EQ(node.findOutput("seconds")->value().toDouble(), 1.0);
  EXPECT_NEAR(node.findOutput("time")->value().toDouble(), 3601.2, 0.01);
  EXPECT_TRUE(node.findOutput("running")->value().toBool());
  const uint64_t frames = pulses(node, "frame");
  clock->now(hour() + 31);
  node.process();
  EXPECT_GT(pulses(node, "frame"), frames);

  const uint64_t stops = pulses(node, "stopped");
  clock->at(hour() + 31, PhFrameStamp::now(), 0.0, false);
  node.process();
  EXPECT_GT(pulses(node, "stopped"), stops);
  EXPECT_FALSE(node.findOutput("running")->value().toBool());
}

TEST(PhTimecodeNodes, AtTimecodeFiresWhenPlayedThroughNotWhenJumpedPast) {
  auto clock = std::make_shared<Clock>();
  PhAtTimecodeNode node;
  node.setDevice(PhRef<PhDeviceResource>(clock));
  node.setAt("01:00:01:00");

  auto step = [&](int64_t label) {
    clock->now(label);
    node.process();
  };
  step(hour() + 20);
  EXPECT_FALSE(node.findOutput("passed")->value().toBool());
  EXPECT_NEAR(node.findOutput("remaining")->value().toDouble(), 0.2, 0.01);
  const uint64_t before = pulses(node, "fired");
  for (int64_t label = hour() + 21; label <= hour() + 30; ++label)
    step(label);
  EXPECT_EQ(pulses(node, "fired") - before, 1u) << "once, on the frame";
  EXPECT_TRUE(node.findOutput("passed")->value().toBool());

  // Located back before it, then over it: not played through.
  step(hour());
  EXPECT_FALSE(node.findOutput("passed")->value().toBool());
  const uint64_t located = pulses(node, "fired");
  step(hour() + 27);
  EXPECT_EQ(pulses(node, "fired"), located);

  // A window lets a locate just past it count.
  node.setWindow(5);
  step(hour());
  step(hour() + 27);
  EXPECT_GT(pulses(node, "fired"), located);

  node.setAt("01:00:01:99");
  step(hour() + 28);
  EXPECT_NE(node.findOutput("error")->value().toString(), "");
}

TEST(PhTimecodeNodes, CuesSayWhereTheClockIsAndFireAsTheyArePlayed) {
  auto clock = std::make_shared<Clock>();
  PhTimecodeCuesNode node;
  node.setDevice(PhRef<PhDeviceResource>(clock));
  node.setCues({{"01:00:01:00", "Doors"},
                {"01:00:02:00", "Lights"},
                {"01:00:04:00", "Bow"}});
  auto step = [&](int64_t label) {
    clock->now(label);
    node.process();
  };
  step(hour());
  EXPECT_EQ(node.findOutput("cue")->value().toString(), "");
  EXPECT_EQ(node.findOutput("next")->value().toString(), "Doors");
  EXPECT_NEAR(node.findOutput("untilNext")->value().toDouble(), 1.0, 0.01);

  const uint64_t fired = pulses(node, "fired");
  const uint64_t changed = pulses(node, "changed");
  for (int64_t label = hour() + 1; label <= hour() + 26; ++label)
    step(label);
  EXPECT_EQ(node.findOutput("cue")->value().toString(), "Doors");
  EXPECT_EQ(pulses(node, "fired") - fired, 1u);
  EXPECT_EQ(pulses(node, "changed") - changed, 1u);

  // A locate into "Lights": in effect at once, but not fired.
  const uint64_t firedBefore = pulses(node, "fired");
  step(hour() + 75);
  EXPECT_EQ(node.findOutput("cue")->value().toString(), "Lights");
  EXPECT_EQ(node.findOutput("index")->value().toDouble(), 1.0);
  EXPECT_EQ(pulses(node, "fired"), firedBefore);
  EXPECT_GT(pulses(node, "changed"), changed + 1);
}
