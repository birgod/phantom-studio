// A device recorded and played round and round in its own place, as whoever
// reads the looper sees it.

#include "PhEngine.hpp"
#include "device/sensor/PhTrackedObjects.hpp"
#include "device/sensor/PhValues.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/device/PhObjectSensorNode.hpp"
#include "graph/nodes/device/PhPublishValuesNode.hpp"
#include "graph/nodes/device/PhSensorLooperNode.hpp"
#include "graph/nodes/device/PhValuesSensorNode.hpp"
#include "os/PhFilePath.hpp"
#include "resource/device/PhGraphValuesResource.hpp"
#include "resource/device/PhSensorLooperResource.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

bool eventually(const std::function<bool()> &done) {
  const auto end = std::chrono::steady_clock::now() + 6s;
  while (!done()) {
    if (std::chrono::steady_clock::now() > end)
      return false;
    std::this_thread::sleep_for(2ms);
  }
  return true;
}

class Fingers final : public PhSensorSourceResource {
public:
  std::shared_ptr<PhObjectSensor> touches =
      std::make_shared<PhObjectSensor>("Touches");
  Fingers() { setSensors({touches}); }
  void at(const std::vector<std::pair<int, float>> &those) {
    PhObjectFrame frame;
    for (const auto &[id, x] : those) {
      PhTrackedObject object;
      object.id = id;
      object.position = PhVector3f(x, 0.0f, 0.5f);
      frame.objects.push_back(object);
    }
    touches->publish(std::move(frame));
  }
  void addAnother() {
    setSensors({touches, std::make_shared<PhObjectSensor>("More")});
  }
};

class PhSensorLooperTest : public testing::Test {
protected:
  // Of each test its own, for ctest runs several at once.
  std::string file = PhFilePath::toUtf8(
      std::filesystem::path(testing::TempDir()) /
      (std::string("phantom looper ") +
       testing::UnitTest::GetInstance()->current_test_info()->name() +
       ".mcap"));
  std::shared_ptr<PhSensorLooperResource> looper =
      std::make_shared<PhSensorLooperResource>();

  void SetUp() override { looper->setPath(file); }
  void TearDown() override {
    looper.reset();
    std::error_code ignored;
    std::filesystem::remove(PhFilePath::fromUtf8(file), ignored);
  }

  // Where the fingers are that a graph is told of, and their ids.
  static std::vector<std::pair<int, float>> seenBy(PhObjectSensorNode &node) {
    node.process();
    std::vector<std::pair<int, float>> all;
    if (const auto frame =
            node.findOutput("frame")->value().getAs<PhObjectFrame>())
      for (const auto &object : frame->objects)
        all.emplace_back(object.id, object.position.x());
    return all;
  }
};

} // namespace

TEST_F(PhSensorLooperTest, OnePedalRecordsPlaysAndRecordsAnew) {
  auto device = std::make_shared<Fingers>();
  looper->setDevice(PhRef<PhSensorSourceResource>(device));
  looper->enable();
  EXPECT_EQ(looper->findSensor("Objects"), device->touches); // the very same
  EXPECT_FALSE(looper->isPlaying());

  device->at({{5, 0.1f}});
  looper->press();
  ASSERT_TRUE(looper->isRecording()) << looper->status().message;
  EXPECT_EQ(looper->findSensor("Objects"), device->touches);
  std::this_thread::sleep_for(60ms);
  device->at({{5, 0.2f}});
  std::this_thread::sleep_for(60ms);

  looper->press();
  ASSERT_TRUE(looper->isPlaying()) << looper->status().message;
  EXPECT_FALSE(looper->isRecording());
  EXPECT_EQ(looper->take(), PhFilePath::shorten(file));
  EXPECT_NEAR(looper->duration(), 0.12f, 0.05f);
  const auto played = looper->find<PhObjectSensor>("Touches");
  ASSERT_TRUE(played);
  EXPECT_NE(played, device->touches);
  // Round and round, and what the device does meanwhile is not in it.
  device->at({{5, 0.9f}});
  std::vector<PhObjectSensor::FramePtr> heard;
  uint64_t seen = 0;
  ASSERT_TRUE(eventually([&] {
    // One may come between the two: the count is of those taken when it is the
    // same before and after.
    const uint64_t now = played->frameCount();
    const auto frames = played->since(seen);
    if (played->frameCount() != now)
      return false;
    heard.insert(heard.end(), frames.begin(), frames.end());
    seen = now;
    return heard.size() >= 9;
  })) << looper->status().message;
  int lastId = 5;
  for (size_t i = 0; i + 2 < 9; i += 3) {
    ASSERT_EQ(heard[i]->objects.size(), 1u);
    EXPECT_FLOAT_EQ(heard[i]->objects[0].position.x(), 0.1f);
    EXPECT_FLOAT_EQ(heard[i + 1]->objects[0].position.x(), 0.2f);
    EXPECT_TRUE(heard[i + 2]->objects.empty());
    // Another finger than the device's, and than the round's before.
    EXPECT_NE(heard[i]->objects[0].id, lastId);
    EXPECT_NE(heard[i]->objects[0].id, 5);
    lastId = heard[i]->objects[0].id;
  }
  EXPECT_TRUE(looper->isStreaming() ||
              eventually([&] { return looper->isStreaming(); }));

  // Over the very file that is played.
  looper->press();
  ASSERT_TRUE(looper->isRecording()) << looper->status().message;
  EXPECT_EQ(looper->findSensor("Objects"), device->touches);
  device->at({{7, 0.6f}});
  std::this_thread::sleep_for(30ms);
  looper->press();
  ASSERT_TRUE(looper->isPlaying()) << looper->status().message;
  const auto again = looper->find<PhObjectSensor>("Touches");
  ASSERT_TRUE(again);
  ASSERT_TRUE(eventually([&] {
    const auto frame = again->latest();
    return frame && !frame->objects.empty() &&
           frame->objects[0].position.x() == 0.6f;
  }));
  looper->goLive();
  EXPECT_EQ(looper->findSensor("Objects"), device->touches);
  looper->play();
  EXPECT_TRUE(looper->isPlaying());
  looper->disable();
}

TEST_F(PhSensorLooperTest, NoFingerIsDraggedOrLeftFromOneToTheOther) {
  auto device = std::make_shared<Fingers>();
  looper->setDevice(PhRef<PhSensorSourceResource>(device));
  looper->enable();
  PhObjectSensorNode node;
  node.setDevice(PhRef<PhSensorSourceResource>(looper));
  device->at({{5, 0.1f}});
  looper->record();
  std::this_thread::sleep_for(40ms);
  device->at({{5, 0.8f}});
  std::this_thread::sleep_for(40ms);
  EXPECT_EQ(seenBy(node), (std::vector<std::pair<int, float>>{{5, 0.8f}}));
  looper->play();
  ASSERT_TRUE(eventually([&] {
    const auto now = seenBy(node);
    return !now.empty() && now[0].second == 0.1f;
  }));
  EXPECT_NE(seenBy(node)[0].first, 5);
  looper->goLive(); // where the finger still is
  EXPECT_EQ(seenBy(node), (std::vector<std::pair<int, float>>{{5, 0.8f}}));
  looper->disable();

  // A take from another day, and a device nobody has touched yet.
  auto untouched = std::make_shared<Fingers>();
  PhSensorLooperResource tomorrow;
  tomorrow.setDevice(PhRef<PhSensorSourceResource>(untouched));
  tomorrow.setTake(looper->take());
  EXPECT_FALSE(tomorrow.isPlaying());
  tomorrow.setPlaying(true);
  tomorrow.enable();
  const auto played = tomorrow.find<PhObjectSensor>();
  ASSERT_TRUE(played);
  EXPECT_TRUE(eventually([&] { return played->frameCount() > 0; }));
  EXPECT_FALSE(untouched->touches->latest());
  tomorrow.goLive();
  ASSERT_TRUE(untouched->touches->latest());
  EXPECT_TRUE(untouched->touches->latest()->objects.empty());
  tomorrow.disable();
}

TEST_F(PhSensorLooperTest, WhatCannotBeRecordedOrPlayedIsSaid) {
  looper->press();
  EXPECT_FALSE(looper->isRecording());
  EXPECT_NE(looper->status().message.find("Choose the device"),
            std::string::npos)
      << looper->status().message;
  looper->play();
  EXPECT_FALSE(looper->isPlaying());

  auto device = std::make_shared<Fingers>();
  looper->setDevice(PhRef<PhSensorSourceResource>(device));
  looper->setDevice(PhRef<PhSensorSourceResource>(looper)); // not itself
  EXPECT_EQ(looper->device().shared(), device);
  looper->press();
  ASSERT_TRUE(looper->isRecording());
  looper->press(); // and nothing came
  EXPECT_FALSE(looper->isPlaying());
  EXPECT_EQ(looper->status().severity, PhSeverity::Warning)
      << looper->status().message;
  EXPECT_FALSE(looper->isEnabled());
  EXPECT_EQ(looper->findSensor("Objects"), device->touches);
  // What the device has is what is offered, as it changes.
  device->addAnother();
  EXPECT_EQ(looper->sensors().size(), 2u);
}

TEST_F(PhSensorLooperTest, ItIsSavedPlaying) {
  auto device = std::make_shared<Fingers>();
  looper->setDevice(PhRef<PhSensorSourceResource>(device));
  device->at({{5, 0.1f}});
  looper->record();
  std::this_thread::sleep_for(20ms);
  looper->play();
  ASSERT_TRUE(looper->isPlaying());
  looper->setRate(2.0f);
  const PhArchive saved =
      PhReflectionArchive::save(looper.get(), looper->typeInfo());
  PhSensorLooperResource opened;
  PhReflectionArchive::load(&opened, opened.typeInfo(), saved);
  EXPECT_TRUE(opened.isPlaying());
  EXPECT_EQ(opened.take(), looper->take());
  EXPECT_FLOAT_EQ(opened.rate(), 2.0f);
  EXPECT_TRUE(opened.findSensor("Objects", "Touches"));
}

// A gesture in a graph: recorded while it is held, repeated once let go of.
TEST_F(PhSensorLooperTest, AGraphLoopsAValueForAsLongAsItWasHeld) {
  auto values = std::make_shared<PhGraphValuesResource>();
  looper->setDevice(PhRef<PhSensorSourceResource>(values));
  PhGraphScene scene;
  const auto add = [&](auto node) {
    scene.graph().addNode(node);
    return node.get();
  };
  auto *publish = add(std::make_shared<PhPublishValuesNode>());
  auto *pedals = add(std::make_shared<PhSensorLooperNode>());
  auto *read = add(std::make_shared<PhValuesSensorNode>());
  publish->setInputNames("level held");
  publish->setDevice(PhRef<PhGraphValuesResource>(values));
  pedals->setLooper(PhRef<PhSensorLooperResource>(looper));
  read->setDevice(PhRef<PhSensorSourceResource>(looper));
  read->setOutputNames("level held");
  const auto step = [&](double level, bool held) {
    publish->findInput("level")->setValue(PhVariant(level));
    publish->findInput("held")->setValue(PhVariant(held));
    pedals->findInput("hold")->setValue(PhVariant(held));
    scene.update(0.005);
    std::this_thread::sleep_for(5ms);
    return read->findOutput("level")->value().toReal();
  };
  scene.load();
  scene.start();
  step(0.0, false);
  EXPECT_FALSE(pedals->findOutput("recording")->value().toBool());
  for (int i = 1; i <= 20; ++i)
    step(0.05 * i, true);
  EXPECT_TRUE(pedals->findOutput("recording")->value().toBool());
  EXPECT_DOUBLE_EQ(step(1.0, true), 1.0); // live, while it is recorded
  for (int i = 0; i < 4; ++i)
    step(1.0, false); // let go of, which is in it
  int rounds = 0, letGo = 0;
  bool wasHeld = false;
  double before = 1.0, phase = 0.0;
  ASSERT_TRUE(eventually([&] {
    const double now = step(-1.0, false); // which is not what is read
    EXPECT_GE(now, 0.0);
    rounds += now < before - 0.5;
    before = now;
    const bool isHeld = read->findOutput("held")->value().toBool();
    letGo += wasHeld && !isHeld;
    wasHeld = isHeld;
    phase = std::max(phase, pedals->findOutput("phase")->value().toReal());
    return rounds >= 3;
  })) << pedals->status().message;
  EXPECT_TRUE(pedals->findOutput("playing")->value().toBool());
  EXPECT_GT(phase, 0.7);
  EXPECT_GE(letGo, 2); // each time round

  pedals->findInput("live")->receivePulse();
  step(-1.0, false);
  EXPECT_DOUBLE_EQ(step(-1.0, false), -1.0);
  EXPECT_FALSE(pedals->findOutput("playing")->value().toBool());

  // The scene stops with the pedal down: the take ends with it.
  step(0.5, true);
  EXPECT_TRUE(looper->isRecording());
  scene.stop();
  EXPECT_FALSE(looper->isRecording());
  scene.unload();
  EXPECT_FALSE(looper->isEnabled());
}
