#include <core/PhFrameStamp.hpp>
#include <device/sensor/PhSensors.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <resource/PhResourceClaim.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <resource/device/PhVideoTimecodeResource.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/nodes/device/PhSensorNodes.hpp>
#include <scene/graph/nodes/time/PhTimecodeNodes.hpp>

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

#include <gtest/gtest.h>

// Reading a timecode between its frames, and the events at a timecode.
namespace {

constexpr int64_t kSecond = 1'000'000'000;

class Clock : public PhSensorSourceResource {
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
  node.setDevice(PhRef<PhSensorSourceResource>(clock));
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
  node.setDevice(PhRef<PhSensorSourceResource>(clock));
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
  node.setDevice(PhRef<PhSensorSourceResource>(clock));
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

// ── Timecode off a video input's frames ────────────────────────────────────

namespace {

// A live input whose frames are handed to it, as a capture card's would be.
class Feed : public PhMediaSource {
public:
  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }
  uint64_t frameCount() const override {
    std::lock_guard lock(mutex);
    return count;
  }
  PhVideoFrame acquireFrame() override {
    std::lock_guard lock(mutex);
    // Asked again after taking the newest: the reader is done with it.
    if (taken == count)
      read = count;
    taken = latest.sequence;
    readChanged.notify_all();
    return latest;
  }
  // Until the reader has read the newest frame and published what it says. A
  // sleep is no measure of that: Windows' lasts 15 ms for 4 asked, and a
  // loaded runner is slower still.
  void waitRead() {
    std::unique_lock lock(mutex);
    readChanged.wait_for(lock, std::chrono::seconds(1),
                         [this] { return read == count; });
  }
  void push(std::optional<PhTimecode> timecode, int64_t timeNs) {
    PhVideoFrame frame;
    frame.width = frame.height = 2;
    frame.format = PhPixelFormat::RGBA8;
    frame.timecode = timecode;
    frame.captureTimeNs = timeNs;
    std::lock_guard lock(mutex);
    frame.sequence = ++count;
    latest = frame;
  }

private:
  mutable std::mutex mutex;
  std::condition_variable readChanged;
  PhVideoFrame latest;
  uint64_t count = 0;
  uint64_t taken = 0;
  uint64_t read = 0;
};

class Card : public PhDeviceResource {
public:
  Card() {
    setServices(
        {std::make_shared<PhMediaService>([this] { return openSource(); })});
  }
  std::shared_ptr<Feed> feed = std::make_shared<Feed>();
  std::shared_ptr<PhMediaSource> openSource() { return feed; }
};

struct VideoTimecode : public ::testing::Test {
  std::shared_ptr<Card> card = std::make_shared<Card>();
  std::shared_ptr<PhVideoTimecodeResource> reader =
      std::make_shared<PhVideoTimecodeResource>();
  PhResourceClaim<PhVideoTimecodeResource> use;
  int64_t clock = 1000 * kSecond;

  void SetUp() override {
    reader->setSource(PhRef<PhResource>(card));
    use.set(reader);
    use.setActive(true);
  }
  void TearDown() override { use.setActive(false); }

  // One frame a `fps`-th of a second after the last, returning once the
  // reader has read it.
  void frame(std::optional<PhTimecode> timecode, double fps) {
    clock += static_cast<int64_t>(1e9 / fps);
    card->feed->push(timecode, clock);
    card->feed->waitRead();
  }
  PhTimecodeSensor::FramePtr newest() {
    return reader->find<PhTimecodeSensor>()->latest();
  }
};

} // namespace

TEST_F(VideoTimecode, ReadsTheLabelsAFeedCarries) {
  const PhTimecode from(10, 0, 0, 0, PhFrameRate::Fps_2997, true);
  for (int i = 0; i < 40; ++i)
    frame(from.plusFrames(i), 29.97);
  const auto latest = newest();
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->timecode.toString(), "10:00:01;09");
  EXPECT_TRUE(latest->running);
  EXPECT_NEAR(latest->speed, 1.0, 0.01);
  EXPECT_EQ(latest->stamp.hostTimeNs, clock) << "the frame's own time";
  EXPECT_NE(reader->getStatus().message.find("29.97 drop-frame"),
            std::string::npos)
      << reader->getStatus().message;

  // Paused on a frame: the label stands, and the code has stopped.
  for (int i = 0; i < 5; ++i)
    frame(from.plusFrames(39), 29.97);
  EXPECT_FALSE(newest()->running);
}

// 59.94 counted a label a pair of frames: read at 29.97 once a whole second
// says so.
TEST_F(VideoTimecode, APairedSignalIsReadAtHalfItsRate) {
  const int64_t from =
      PhTimecode(1, 0, 0, 20, PhFrameRate::Fps_2997, true).toFrameNumber();
  for (int i = 0; i < 160; ++i) {
    // The card says its own rate; the labels count half of it.
    const PhTimecode half =
        PhTimecode::fromFrameNumber(from + i / 2, PhFrameRate::Fps_2997, true);
    frame(PhTimecode(half.hours(), half.minutes(), half.seconds(),
                     half.frames(), PhFrameRate::Fps_5994, true),
          59.94);
  }
  const auto latest = newest();
  ASSERT_TRUE(latest);
  EXPECT_EQ(latest->timecode.rate(), PhFrameRate::Fps_2997);
  EXPECT_EQ(latest->timecode.toString(), "01:00:03;09");
  EXPECT_NEAR(latest->speed, 1.0, 0.05);
}

TEST_F(VideoTimecode, SaysWhenTheFramesCarryNone) {
  for (int i = 0; i < 40; ++i)
    frame(std::nullopt, 25.0);
  EXPECT_NE(reader->getStatus().message.find("carry no timecode"),
            std::string::npos)
      << reader->getStatus().message;
  EXPECT_FALSE(reader->find<PhTimecodeSensor>()->latest());
}

TEST_F(VideoTimecode, ARateCanBeSaid) {
  reader->setDetectRate(false);
  reader->setRate(PhTimecodeRate::Fps_2997);
  const PhTimecode from(10, 0, 0, 0, PhFrameRate::Fps_2997, true);
  for (int i = 0; i < 10; ++i)
    frame(from.plusFrames(i), 29.97);
  const auto latest = newest();
  ASSERT_TRUE(latest);
  EXPECT_FALSE(latest->timecode.isDropFrame());
  EXPECT_EQ(latest->timecode.toString(), "10:00:00:09");
}
