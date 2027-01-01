// What a show can know of how it keeps up: the Performance node in a graph, and
// the slow frames in the log.

#include <core/PhLog.hpp>
#include <core/PhStepProfile.hpp>
#include <gpu/PhGpuMeter.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/PhSlowStepLog.hpp>
#include <scene/graph/nodes/debug/PhPerformanceNode.hpp>
#include "PhGraphAssetsTest.hpp"
#include "PhSlowPhysics.hpp"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <vector>

namespace {

using namespace std::chrono_literals;

// Takes its time each frame, and once some more.
struct Load {
  std::atomic<int> ms{0};
  std::atomic<int> onceMs{0};
  void work() {
    std::this_thread::sleep_for(
        std::chrono::milliseconds(ms + onceMs.exchange(0)));
  }
};

class HeavyNode : public PhGraphNode {
public:
  HeavyNode() {
    setName("Heavy");
    setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  }
  void process() override { load.work(); }
  Load load;
};

class HeavyComponent : public PhComponent3d {
public:
  void onUpdate(double) override { load.work(); }
  Load load;
};

class SlowLines : public PhLog::Sink {
public:
  void write(const PhLog::Record &record) override {
    const std::lock_guard lock(_mutex);
    if (record.message.starts_with("Slow: "))
      _lines.emplace_back(record.message);
  }
  std::vector<std::string> lines() const {
    const std::lock_guard lock(_mutex);
    return _lines;
  }

private:
  mutable std::mutex _mutex;
  std::vector<std::string> _lines;
};

class PhPerformanceNodeTest : public PhGraphAssetsTest {
protected:
  void TearDown() override {
    for (const auto &path : playing)
      scenes().unregisterScene(path);
    PhGraphAssetsTest::TearDown();
  }
  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }
  std::shared_ptr<PhSceneRuntime> play(const std::string &name,
                                       std::shared_ptr<PhScene> scene) {
    scene->setFrameRate(PhFrameRate::Fps_60);
    const std::string path = "/show/assets/" + name + ".asset";
    EXPECT_TRUE(scenes().registerScene(path, scene));
    EXPECT_TRUE(scenes().loadScene(scene->id()));
    playing.push_back(path);
    auto runtime = scenes().findRuntimeForSceneId(scene->id());
    runtime->setThreaded(true);
    runtime->start();
    return runtime;
  }
  // What a node gives, read where it is made.
  static PhVariant given(PhSceneRuntime &runtime, const PhGraphNode *node,
                         const char *output) {
    PhVariant value;
    runtime.runTaskSync(
        [&](PhScene &) { value = node->findOutput(output)->value(); });
    return value;
  }
  static bool within(std::chrono::seconds most,
                     const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + most;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      std::this_thread::sleep_for(20ms);
    }
    return true;
  }

  std::vector<std::string> playing;
};

} // namespace

TEST_F(PhPerformanceNodeTest, ItSaysHowItsOwnSceneKeepsUp) {
  auto scene = std::make_shared<PhGraphScene>();
  auto *node = add<PhPerformanceNode>(*scene);
  auto *heavy = add<HeavyNode>(*scene);
  heavy->load.ms = 5;
  EXPECT_FALSE(PhStepProfile::isWatched());
  const auto runtime = play("Show", scene);
  const auto number = [&](const char *output) {
    return given(*runtime, node, output).toReal();
  };
  ASSERT_TRUE(within(20s, [&] { return number("frameTime") >= 5.0; }));
  EXPECT_TRUE(PhStepProfile::isWatched());
  EXPECT_TRUE(PhGpuMeter::isWatched());
  EXPECT_DOUBLE_EQ(number("targetFps"), 60.0);
  EXPECT_NEAR(number("load"), number("frameTime") * 0.06, 1e-3);
  EXPECT_GE(number("longestFrameTime"), number("frameTime"));
  EXPECT_GT(number("fps"), 20.0);
  EXPECT_GT(number("memory"), 1.0);
  EXPECT_GE(number("gpuLoad"), 0.0);

  // More than a frame has.
  heavy->load.ms = 25;
  EXPECT_TRUE(
      within(20s, [&] { return given(*runtime, node, "late").toBool(); }));
  EXPECT_TRUE(within(20s, [&] { return number("load") > 1.4; }));
  heavy->load.ms = 0;
  EXPECT_TRUE(
      within(20s, [&] { return !given(*runtime, node, "late").toBool(); }));

  // A show that has stopped is not measured.
  runtime->stop();
  EXPECT_TRUE(within(20s, [] {
    return !PhStepProfile::isWatched() && !PhGpuMeter::isWatched();
  }));
}

TEST_F(PhPerformanceNodeTest, ItLooksAtAnotherSceneWhenTold) {
  auto stage = std::make_shared<PhScene3d>();
  auto component = std::make_shared<HeavyComponent>();
  component->load.ms = 9;
  stage->rootNode()
      ->addChild(std::make_unique<PhNode3d>("Wall"))
      ->addComponent(component);
  play("Stage", stage);

  auto scene = std::make_shared<PhGraphScene>();
  auto *node = add<PhPerformanceNode>(*scene);
  node->setSceneId(stage->id());
  const auto runtime = play("Watcher", scene);
  const auto frameTime = [&] {
    return given(*runtime, node, "frameTime").toReal();
  };
  EXPECT_TRUE(within(20s, [&] { return frameTime() >= 9.0; }));

  // They are offered by their names.
  const std::string options = node->sceneOptions();
  EXPECT_NE(options.find(stage->id() + "\tStage\n"), std::string::npos);
  EXPECT_NE(options.find(scene->id() + "\tWatcher\n"), std::string::npos);

  // Closed, it takes nothing.
  scenes().unregisterScene(playing.front());
  EXPECT_TRUE(within(20s, [&] { return frameTime() == 0.0; }));
}

TEST_F(PhPerformanceNodeTest, ItTellsOfSlowMotion) {
  PhSlowPhysics physics;
  auto stage = std::make_shared<PhScene3d>();
  PhSlowPhysics::addWorldTo(*stage);
  play("Stage", stage);
  auto scene = std::make_shared<PhGraphScene>();
  auto *node = add<PhPerformanceNode>(*scene);
  node->setSceneId(stage->id());
  const auto runtime = play("Watcher", scene);
  const auto number = [&](const char *output) {
    return given(*runtime, node, output).toReal();
  };
  EXPECT_TRUE(within(20s, [&] { return number("speed") > 0.95; }));
  physics.setSolveMs(40);
  EXPECT_TRUE(within(20s, [&] {
    return number("speed") < 0.6 && number("solveTime") >= 40.0 &&
           given(*runtime, node, "late").toBool();
  }));
}

TEST_F(PhPerformanceNodeTest, TheSlowFramesAreWrittenIntoTheLog) {
  const auto log = std::make_shared<SlowLines>();
  PhLog::addSink(log);
  auto stage = std::make_shared<PhScene3d>();
  auto component = std::make_shared<HeavyComponent>();
  stage->rootNode()
      ->addChild(std::make_unique<PhNode3d>("Wall"))
      ->addComponent(component);
  play("Stage", stage);
  const auto of = [&](const char *text) {
    return static_cast<int>(
        std::ranges::count_if(log->lines(), [&](const std::string &line) {
          return line.find(text) != std::string::npos;
        }));
  };
  {
    // One line, and the next only as it goes.
    const PhSlowStepLog slow(1h);
    std::this_thread::sleep_for(300ms);
    component->load.onceMs = 80;
    ASSERT_TRUE(within(20s, [&] { return of("Slow: Stage: ") == 1; }));
    for (int i = 0; i < 3; ++i) {
      component->load.onceMs = 90 + 10 * i;
      std::this_thread::sleep_for(300ms);
    }
    EXPECT_EQ(log->lines().size(), 1u);
  }
  const auto lines = log->lines();
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_NE(lines[1].find("frames within"), std::string::npos) << lines[1];
  EXPECT_NE(lines[1].find("ms of the 16.7 it has: updating 1"),
            std::string::npos)
      << lines[1];
  EXPECT_NE(lines[1].find("Heaviest: Wall ("), std::string::npos) << lines[1];
  EXPECT_FALSE(PhStepProfile::isWatched());
  // Nobody asks any more.
  component->load.onceMs = 80;
  std::this_thread::sleep_for(700ms);
  EXPECT_EQ(log->lines().size(), 2u);
}
