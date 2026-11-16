#include <PhEngine.hpp>
#include <core/PhProvided.hpp>
#include <core/PhSubsystem.hpp>
#include <scene/PhSceneServer.hpp>

#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

class PhEngineTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }
};

// What a worker posts runs on the thread that updates, at the next update,
// in the order it was posted -- and not before.
TEST_F(PhEngineTest, PostedTasksRunAtTheNextUpdate) {
  auto &engine = PhEngine::getInstance();
  const std::thread::id updater = std::this_thread::get_id();
  std::vector<int> ran;
  std::thread::id ranOn;

  std::thread worker([&] {
    engine.post([&] {
      ranOn = std::this_thread::get_id();
      ran.push_back(1);
    });
    engine.post([&] { ran.push_back(2); });
  });
  worker.join();
  EXPECT_TRUE(ran.empty());

  engine.update();
  EXPECT_EQ(ran, (std::vector<int>{1, 2}));
  EXPECT_EQ(ranOn, updater);

  engine.update();
  EXPECT_EQ(ran.size(), 2u); // once only
}

// A task that throws is logged and does not keep the rest from running.
TEST_F(PhEngineTest, ThrowingTaskDoesNotStopTheOthers) {
  auto &engine = PhEngine::getInstance();
  bool after = false;
  engine.post([] { throw std::runtime_error("posted failure"); });
  engine.post([&] { after = true; });
  engine.update();
  EXPECT_TRUE(after);
}

// A task posted from a task waits for the update after.
TEST_F(PhEngineTest, TaskPostedDuringUpdateWaitsForTheNext) {
  auto &engine = PhEngine::getInstance();
  int count = 0;
  engine.post([&] {
    ++count;
    engine.post([&] { ++count; });
  });
  engine.update();
  EXPECT_EQ(count, 1);
  engine.update();
  EXPECT_EQ(count, 2);
}

namespace {

// What happened to the probes, in order.
std::vector<std::string> g_events;

template <int N> class PhProbeSubsystem : public PhSubsystem {
public:
  explicit PhProbeSubsystem(bool succeeds = true) : _succeeds(succeeds) {}
  ~PhProbeSubsystem() override {
    g_events.push_back("destroy " + std::to_string(N));
  }
  bool initialize() override {
    g_events.push_back("init " + std::to_string(N));
    return _succeeds;
  }
  void finalize() override { g_events.push_back("fini " + std::to_string(N)); }

private:
  bool _succeeds;
};

} // namespace

// The engine's own are there once it is up, and getSubsystem() and
// findSubsystem() are two ways to the same one.
TEST_F(PhEngineTest, TheEnginesOwnSubsystemsAreThere) {
  auto &engine = PhEngine::getInstance();
  EXPECT_EQ(&engine.getSubsystem<PhSceneServer>(),
            engine.findSubsystem<PhSceneServer>());
  EXPECT_EQ(engine.findSubsystem<PhProbeSubsystem<0>>(), nullptr);
  const auto names = engine.getSubsystemTypeNames();
  EXPECT_NE(std::ranges::find(names, "SceneServer"), names.end());
  EXPECT_TRUE(engine.getSubsystem("SceneServer").isValid());
}

// A plugin's subsystem comes up as it is registered, and goes -- finalized,
// then destroyed, the last registered first -- when the plugin does.
TEST_F(PhEngineTest, APluginsSubsystemsComeAndGoWithIt) {
  auto &engine = PhEngine::getInstance();
  g_events.clear();
  {
    PhProvided::Scope scope("ProbePlugin");
    ASSERT_TRUE(
        engine.registerSubsystem(std::make_unique<PhProbeSubsystem<1>>()));
    ASSERT_TRUE(
        engine.registerSubsystem(std::make_unique<PhProbeSubsystem<2>>()));
  }
  EXPECT_EQ(g_events, (std::vector<std::string>{"init 1", "init 2"}));
  EXPECT_NE(engine.findSubsystem<PhProbeSubsystem<1>>(), nullptr);
  EXPECT_NE(engine.findSubsystem<PhProbeSubsystem<2>>(), nullptr);

  engine.removeSubsystemsOf("SomeOtherPlugin");
  EXPECT_NE(engine.findSubsystem<PhProbeSubsystem<1>>(), nullptr);

  g_events.clear();
  engine.removeSubsystemsOf("ProbePlugin");
  EXPECT_EQ(g_events, (std::vector<std::string>{"fini 2", "destroy 2", "fini 1",
                                                "destroy 1"}));
  EXPECT_EQ(engine.findSubsystem<PhProbeSubsystem<1>>(), nullptr);
  EXPECT_EQ(engine.findSubsystem<PhProbeSubsystem<2>>(), nullptr);

  // And it can come back, as a plugin enabled again would bring it.
  {
    PhProvided::Scope scope("ProbePlugin");
    EXPECT_TRUE(
        engine.registerSubsystem(std::make_unique<PhProbeSubsystem<1>>()));
  }
  EXPECT_NE(engine.findSubsystem<PhProbeSubsystem<1>>(), nullptr);
  engine.removeSubsystemsOf("ProbePlugin");
  EXPECT_EQ(engine.findSubsystem<PhProbeSubsystem<1>>(), nullptr);
}

// One that does not come up is not kept.
TEST_F(PhEngineTest, ASubsystemThatFailsToInitializeIsNotKept) {
  auto &engine = PhEngine::getInstance();
  PhProvided::Scope scope("ProbePlugin");
  EXPECT_FALSE(engine.registerSubsystem(
      std::make_unique<PhProbeSubsystem<3>>(/*succeeds=*/false)));
  EXPECT_EQ(engine.findSubsystem<PhProbeSubsystem<3>>(), nullptr);
}

// A running engine's subsystem is never swapped out from under whoever holds
// it: a second of the same type is refused, plugin or not.
TEST_F(PhEngineTest, ARunningEnginesSubsystemIsNotReplaced) {
  auto &engine = PhEngine::getInstance();
  auto *scenes = engine.findSubsystem<PhSceneServer>();
  {
    PhProvided::Scope scope("ProbePlugin");
    EXPECT_FALSE(engine.registerSubsystem(std::make_unique<PhSceneServer>()));
  }
  EXPECT_EQ(engine.findSubsystem<PhSceneServer>(), scenes);
}
