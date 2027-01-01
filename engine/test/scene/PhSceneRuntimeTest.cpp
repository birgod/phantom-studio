#include <PhEngine.hpp>
#include <command/PhCommand.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhFrameRate.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectAffinity.hpp>
#include <core/PhStepProfile.hpp>
#include <device/sensor/PhSensors.hpp>
#include <event/PhEventQueue.hpp>
#include <event/PhEventServer.hpp>
#include <math/PhTransform.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhScene.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include "PhSlowPhysics.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

class RecordingScene : public PhScene {
public:
  RecordingScene() : PhScene(SceneType::Custom) {}

  std::vector<uint64_t> sequences;
  std::vector<uint32_t> keys;
  std::thread::id eventThread;
  std::mutex mutex;
  std::condition_variable eventCv;

  void onSceneEvent(const PhEventEnvelope &envelope) override {
    std::lock_guard lock(mutex);
    sequences.push_back(envelope.sequence);
    if (const auto *move = std::get_if<PhMouseMoveEvent>(&envelope.event))
      keys.push_back(static_cast<uint32_t>(move->x));
    eventThread = std::this_thread::get_id();
    eventCv.notify_all();
  }
};

class RuntimeOrderScene : public RecordingScene {
public:
  bool taskRan = false;
  bool eventSawTask = false;

  void onSceneEvent(const PhEventEnvelope &envelope) override {
    eventSawTask = taskRan;
    RecordingScene::onSceneEvent(envelope);
  }
};

class LifecycleScene : public RecordingScene {
public:
  int loadCount = 0;
  int unloadCount = 0;
  int startCount = 0;
  int stopCount = 0;
  int pauseCount = 0;
  int resumeCount = 0;
  int updateCount = 0;

  void onSceneLoad() override { ++loadCount; }
  void onSceneUnload() override { ++unloadCount; }
  void onSceneStart() override { ++startCount; }
  void onSceneStop() override { ++stopCount; }
  void onScenePause() override { ++pauseCount; }
  void onSceneResume() override { ++resumeCount; }
  void onSceneUpdate(double) override { ++updateCount; }
};

class CountingScene : public PhScene {
public:
  CountingScene() : PhScene(SceneType::Custom) {}

  std::mutex mutex;
  std::vector<std::chrono::steady_clock::time_point> updates;

  void onSceneUpdate(double) override {
    std::lock_guard lock(mutex);
    updates.push_back(std::chrono::steady_clock::now());
  }
};

// One whose every step takes as long as it is told.
class HeavyScene : public PhScene {
public:
  HeavyScene() : PhScene(SceneType::Custom) {}

  std::atomic<int> stepMs{0};

  void onSceneUpdate(double) override {
    std::this_thread::sleep_for(std::chrono::milliseconds(stepMs.load()));
  }
};

class DirectoryScene : public PhScene {
public:
  DirectoryScene() : PhScene(SceneType::Custom) { object.setName("Initial"); }

  PhObject object;
  mutable std::mutex collectMutex;
  mutable std::thread::id collectThread;

  std::vector<PhObject *> collectObjects() const override {
    std::lock_guard lock(collectMutex);
    collectThread = std::this_thread::get_id();
    return {const_cast<PhObject *>(&object)};
  }
};

PhEventEnvelope keyEvent(uint64_t sequence, uint32_t keycode) {
  return PhEventEnvelope{
      .source = PhEventSource::Qt,
      .target =
          {
              .kind = PhEventTargetKind::Viewport,
              .ownerId = "scene",
              .viewportId = 7,
          },
      .sequence = sequence,
      .event =
          PhMouseMoveEvent{
              .x = static_cast<float>(keycode),
              .y = 0.0f,
              .dx = 0.0f,
              .dy = 0.0f,
          },
  };
}

bool directoryContainsName(
    const std::shared_ptr<const PhSceneObjectDirectory> &directory,
    const std::string &name) {
  if (!directory)
    return false;
  return std::any_of(directory->objects.begin(), directory->objects.end(),
                     [&name](const PhSceneObjectDirectoryEntry &entry) {
                       return entry.name == name;
                     });
}

} // namespace

TEST(PhSceneRuntimeTest, ProcessesEventsInFifoOrderWhileStopped) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);

  runtime.postEvent(keyEvent(10, 1));
  runtime.postEvent(keyEvent(11, 2));
  runtime.update();

  EXPECT_EQ(scene->sequences, (std::vector<uint64_t>{10, 11}));
  EXPECT_EQ(scene->keys, (std::vector<uint32_t>{1, 2}));
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);
}

// Whoever starts or stops a scene, its runtime says so: what the editor
// listens to so a scene played by a script or a remote tool shows as playing.
TEST(PhSceneRuntimeTest, SaysWhenTheSceneStartsAndStops) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);
  std::vector<PhScene::SceneState> told;
  runtime.setStateCallback(
      [&](PhScene::SceneState state) { told.push_back(state); });
  runtime.start();
  runtime.update();
  runtime.update();
  runtime.pause();
  runtime.stop();
  runtime.update();
  EXPECT_EQ(told, (std::vector{PhScene::SceneState::Running,
                               PhScene::SceneState::Paused,
                               PhScene::SceneState::Stopped}));
}

TEST(PhSceneRuntimeTest, ProcessesEventsWhilePaused) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);

  runtime.start();
  runtime.pause();
  runtime.postEvent(keyEvent(20, 3));
  runtime.update();

  EXPECT_EQ(scene->sequences, (std::vector<uint64_t>{20}));
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Paused);

  runtime.stop();
}

TEST(PhSceneRuntimeTest, DedicatedRuntimeOwnsEventDispatch) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  const auto callerThread = std::this_thread::get_id();
  // setThreaded spins the loop; events dispatch on it regardless of play state.
  runtime.postEvent(keyEvent(30, 4));

  {
    std::unique_lock lock(scene->mutex);
    ASSERT_TRUE(
        scene->eventCv.wait_for(lock, std::chrono::seconds(2), [&scene] {
          return !scene->sequences.empty();
        }));
  }

  runtime.setThreaded(false); // join the loop thread

  EXPECT_NE(scene->eventThread, callerThread);
  EXPECT_EQ(scene->sequences, (std::vector<uint64_t>{30}));
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);
}

namespace {

struct ThreadRecordingCommand : public PhCommand {
  std::vector<std::thread::id> *threads;
  explicit ThreadRecordingCommand(std::vector<std::thread::id> *t)
      : threads(t) {}
  void execute() override { threads->push_back(std::this_thread::get_id()); }
  void undo() override { threads->push_back(std::this_thread::get_id()); }
  std::string name() const override { return "Record"; }
};

} // namespace

// Ctrl+Z arrives on the editor's thread while the loop walks the scene: a
// command executed by a task is undone and redone on the loop thread, and left
// alone once its runtime is gone.
TEST(PhSceneRuntimeTest, CommandsExecutedOnTheLoopAreReplayedThere) {
  PhCommandServer cs;
  std::vector<std::thread::id> threads;
  auto runtime =
      std::make_unique<PhSceneRuntime>(std::make_shared<RecordingScene>());
  runtime->setThreaded(true);

  ASSERT_TRUE(runtime->runTaskSync([&](PhScene &) {
    cs.execute(std::make_unique<ThreadRecordingCommand>(&threads));
  }));
  cs.undo();
  cs.redo();
  ASSERT_EQ(threads.size(), 3u);
  EXPECT_NE(threads[0], std::this_thread::get_id());
  EXPECT_EQ(threads[1], threads[0]);
  EXPECT_EQ(threads[2], threads[0]);

  runtime.reset();
  cs.undo();
  cs.redo();
  EXPECT_EQ(threads.size(), 3u);
}

// A runtime going away (its scene closed) takes its commands out of the
// engine's history, a runtime without a thread of its own too.
TEST(PhSceneRuntimeTest, ClosingARuntimeDropsItsCommands) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhCommandServer>())
    engine.registerSubsystem(std::make_unique<PhCommandServer>());
  auto *cs = engine.findSubsystem<PhCommandServer>();
  ASSERT_NE(cs, nullptr);
  cs->clear();

  std::vector<std::thread::id> threads;
  cs->execute(std::make_unique<ThreadRecordingCommand>(&threads)); // no scene
  auto runtime =
      std::make_unique<PhSceneRuntime>(std::make_shared<RecordingScene>());
  ASSERT_TRUE(runtime->runTaskSync([&](PhScene &) {
    cs->execute(std::make_unique<ThreadRecordingCommand>(&threads));
  }));
  cs->undo();
  EXPECT_EQ(threads.size(), 3u);
  ASSERT_TRUE(cs->canRedo());

  runtime.reset();
  EXPECT_EQ(cs->historyNames(), (std::vector<std::string>{"Record"}));
  EXPECT_FALSE(cs->canRedo());
  cs->undo();
  EXPECT_EQ(threads.size(), 4u);
  cs->clear();
}

TEST(PhSceneRuntimeTest, ProcessesTasksInFifoOrderWhileStopped) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);
  std::vector<int> order;

  runtime.postTask([&order](PhScene &) { order.push_back(1); });
  runtime.postTask([&order](PhScene &) { order.push_back(2); });
  runtime.update();

  EXPECT_EQ(order, (std::vector<int>{1, 2}));
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);
}

// What moves by itself is drawn at the step's moment: stopped or not, and on
// one clock for all scenes, which show each other's pictures.
TEST(PhSceneRuntimeTest, EveryStepHasAMomentOnTheScenesClock) {
  struct ContentScene : RecordingScene {
    std::vector<double> moments;
    void updateContent() override { moments.push_back(contentTime()); }
  };
  auto one = std::make_shared<ContentScene>();
  auto other = std::make_shared<ContentScene>();
  PhSceneRuntime first(one), second(other);
  const auto before = std::chrono::steady_clock::now();
  first.stepOnce();
  second.stepOnce();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  first.stepOnce();
  const double took =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - before)
          .count();
  ASSERT_EQ(one->moments.size(), 2u);
  ASSERT_EQ(other->moments.size(), 1u);
  EXPECT_GE(other->moments[0], one->moments[0]);
  EXPECT_GE(one->moments[1], other->moments[0] + 0.02);
  EXPECT_LE(one->moments[1] - one->moments[0], took);
}

TEST(PhSceneRuntimeTest, FlushProcessesQueuedRuntimeWork) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);

  runtime.postTask([](PhScene &scene) {
    static_cast<DirectoryScene &>(scene).object.setName("Flushed");
  });
  runtime.flush();

  EXPECT_EQ(scene->object.name(), "Flushed");
  EXPECT_TRUE(
      directoryContainsName(runtime.latestObjectDirectory(), "Flushed"));
}

TEST(PhSceneRuntimeTest, RunTaskSyncProcessesNonThreadedRuntime) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);

  const bool ran = runtime.runTaskSync([](PhScene &scene) {
    static_cast<DirectoryScene &>(scene).object.setName("Sync");
  });

  EXPECT_TRUE(ran);
  EXPECT_EQ(scene->object.name(), "Sync");
  EXPECT_TRUE(directoryContainsName(runtime.latestObjectDirectory(), "Sync"));
}

TEST(PhSceneRuntimeTest, RunTaskSyncWaitsForThreadedRuntime) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  const auto callerThread = std::this_thread::get_id();
  std::thread::id taskThread;
  runtime.start();
  const bool ran = runtime.runTaskSync([&taskThread](PhScene &scene) {
    taskThread = std::this_thread::get_id();
    static_cast<DirectoryScene &>(scene).object.setName("ThreadedSync");
  });
  runtime.stop();

  EXPECT_TRUE(ran);
  EXPECT_NE(taskThread, callerThread);
  EXPECT_EQ(scene->object.name(), "ThreadedSync");
}

TEST(PhSceneRuntimeTest, RunTaskSyncRunsInlineOnRuntimeThread) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  std::mutex mutex;
  std::condition_variable cv;
  bool completed = false;
  bool nestedRan = false;
  std::thread::id outerThread;
  std::thread::id nestedThread;

  runtime.start();
  runtime.postTask([&](PhScene &) {
    outerThread = std::this_thread::get_id();
    nestedRan = runtime.runTaskSync([&](PhScene &scene) {
      nestedThread = std::this_thread::get_id();
      static_cast<DirectoryScene &>(scene).object.setName("NestedSync");
    });
    {
      std::lock_guard lock(mutex);
      completed = true;
    }
    cv.notify_all();
  });

  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(2),
                            [&completed] { return completed; }));
  }
  runtime.stop();

  EXPECT_TRUE(nestedRan);
  EXPECT_EQ(nestedThread, outerThread);
  EXPECT_EQ(scene->object.name(), "NestedSync");
}

TEST(PhSceneRuntimeTest, PublishesLifecycleSnapshotAtSafePoints) {
  auto scene = std::make_shared<LifecycleScene>();
  scene->setAutoStart(false);
  PhSceneRuntime runtime(scene);

  auto snapshot = runtime.lifecycleSnapshot();
  EXPECT_EQ(snapshot.sceneId, scene->id());
  EXPECT_EQ(snapshot.sceneType, PhScene::SceneType::Custom);
  EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Stopped);
  EXPECT_FALSE(snapshot.loaded);
  EXPECT_FALSE(snapshot.autoStart);

  runtime.load();
  snapshot = runtime.lifecycleSnapshot();
  EXPECT_TRUE(snapshot.loaded);
  EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Stopped);

  runtime.start();
  snapshot = runtime.lifecycleSnapshot();
  EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Running);

  runtime.pause();
  snapshot = runtime.lifecycleSnapshot();
  EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Paused);

  runtime.unload();
  snapshot = runtime.lifecycleSnapshot();
  EXPECT_FALSE(snapshot.loaded);
  EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Stopped);
}

TEST(PhSceneRuntimeTest, RunsLifecycleTransitionsOnThreadedRuntime) {
  auto scene = std::make_shared<LifecycleScene>();
  scene->setAutoStart(false);
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  // The lifecycle snapshot is republished at each step's safe point, so poll it
  // rather than assuming a control takes effect on the caller thread.
  auto waitForState = [&runtime](PhScene::SceneState state) {
    for (int i = 0; i < 400; ++i) {
      if (runtime.lifecycleSnapshot().sceneState == state)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
  };

  runtime.start();
  EXPECT_TRUE(waitForState(PhScene::SceneState::Running));

  runtime.pause();
  EXPECT_TRUE(waitForState(PhScene::SceneState::Paused));

  runtime.resume();
  EXPECT_TRUE(waitForState(PhScene::SceneState::Running));

  runtime.stop();
  EXPECT_TRUE(waitForState(PhScene::SceneState::Stopped));

  // Join the loop so the transition counters are safe to read.
  runtime.setThreaded(false);
  EXPECT_EQ(scene->startCount, 1);
  EXPECT_EQ(scene->pauseCount, 1);
  EXPECT_EQ(scene->resumeCount, 1);
  EXPECT_EQ(scene->stopCount, 1);
}

// The threaded loop has to hold its rate on average, not just come close each
// frame: a loop that ran each frame a fraction of a millisecond long (as it did
// on Windows, at 59fps) drifts against a 60Hz output and shows one frame twice
// every second.
TEST(PhSceneRuntimeTest, ThreadedRuntimeHoldsTargetRate) {
  auto scene = std::make_shared<CountingScene>();
  scene->setAutoStart(false);
  scene->setFrameRate(PhFrameRate::Fps_60);
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  runtime.start();

  std::this_thread::sleep_for(std::chrono::milliseconds(2500));
  // The reading shown to the user: an average, so it sits on the rate rather
  // than swinging around it frame to frame.
  const float reported = runtime.currentFPS();
  runtime.stop();
  runtime.setThreaded(false);
  EXPECT_NEAR(reported, 60.0f, 0.5f);

  // Timed from frame to frame rather than counted over a wall-clock window,
  // which alone would be off by up to a frame -- half a frame per second here.
  // The first half second is skipped to let the schedule settle.
  const auto &updates = scene->updates;
  ASSERT_GT(updates.size(), 60u);
  const size_t first = 30;
  const size_t last = updates.size() - 1;
  const double seconds =
      std::chrono::duration<double>(updates[last] - updates[first]).count();
  const double rate = static_cast<double>(last - first) / seconds;
  EXPECT_NEAR(rate, 60.0, 0.2);
}

TEST(PhSceneRuntimeTest, StepTimesSayWhetherASceneKeepsUp) {
  auto scene = std::make_shared<HeavyScene>();
  scene->setAutoStart(false);
  scene->setFrameRate(PhFrameRate::Fps_60);
  scene->stepMs = 5;
  PhSceneRuntime runtime(scene);
  EXPECT_EQ(runtime.stepTimes().stepMs, 0.0f);
  runtime.setThreaded(true);
  runtime.start();
  // Two readings: the first has the start in it.
  const auto settle = [] {
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
  };
  settle();
  const auto light = runtime.stepTimes();
  EXPECT_GE(light.stepMs, 5.0f);
  EXPECT_LT(light.stepMs, 16.0f);
  EXPECT_GE(light.longestStepMs, light.stepMs);
  EXPECT_FALSE(light.isLate);

  scene->stepMs = 30;
  settle();
  const auto heavy = runtime.stepTimes();
  EXPECT_GE(heavy.stepMs, 30.0f);
  EXPECT_TRUE(heavy.isLate);

  // Slower than its rate because something outside it says when: not late.
  scene->stepMs = 1;
  runtime.setStepsOnRequest(true);
  for (int i = 0; i < 30; ++i) {
    runtime.requestStep();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_LT(runtime.currentFPS(), 30.0f);
  EXPECT_FALSE(runtime.stepTimes().isLate);
  runtime.stop();
  runtime.setThreaded(false);
}

// Neither its rate nor its steps tell that its time goes slower than the
// clock's.
TEST(PhSceneRuntimeTest, AScenePhysicsHoldsUpSaysHowFastItGoes) {
  PhSlowPhysics physics;
  const auto scene = std::make_shared<PhScene3d>();
  scene->setAutoStart(false);
  scene->setFrameRate(PhFrameRate::Fps_60);
  PhSlowPhysics::addWorldTo(*scene);
  PhSceneRuntime runtime(scene);
  const PhStepProfile::Watch watch;
  runtime.setThreaded(true);
  runtime.start();
  const auto settle = [] {
    std::this_thread::sleep_for(std::chrono::milliseconds(1200));
  };
  physics.setSolveMs(3);
  settle();
  const auto light = runtime.stepTimes();
  EXPECT_GE(light.solveMs, 3.0f);
  EXPECT_GT(light.speed, 0.95f);
  EXPECT_FALSE(light.isLate);

  // Three frames long: one of them goes on, two or three wait.
  physics.setSolveMs(45);
  settle();
  const auto heavy = runtime.stepTimes();
  EXPECT_GE(heavy.solveMs, 45.0f);
  EXPECT_GT(heavy.speed, 0.15f);
  EXPECT_LT(heavy.speed, 0.45f);
  EXPECT_LT(heavy.stepMs, 16.0f) << "not in the steps";
  EXPECT_TRUE(heavy.isLate);

  // Each step says it of itself.
  const auto steps = runtime.profile().steps();
  ASSERT_GT(steps.size(), 30u);
  int held = 0, solved = 0;
  for (auto it = steps.end() - 30; it != steps.end(); ++it) {
    EXPECT_FALSE(it->heldMs > 0.0f && it->solveMs > 0.0f) << it->number;
    held += it->heldMs > 0.0f ? 1 : 0;
    solved += it->solveMs >= 45.0f ? 1 : 0;
  }
  EXPECT_GE(held, 15);
  EXPECT_GE(solved, 5);

  // Longer than what is told at once: as long as the last, and standing still.
  physics.setSolveMs(1500);
  settle();
  const auto stuck = runtime.stepTimes();
  EXPECT_GE(stuck.solveMs, 45.0f);
  EXPECT_LT(stuck.speed, 0.1f);

  physics.setSolveMs(0);
  settle();
  settle();
  EXPECT_GT(runtime.stepTimes().speed, 0.95f);
  EXPECT_FALSE(runtime.stepTimes().isLate);
  runtime.stop();
  runtime.setThreaded(false);
}

// Taken on frame by frame it waits for each solve, and loses none of its time.
TEST(PhSceneRuntimeTest, ASceneTakenOnByHandIsNotHeldUpByItsPhysics) {
  PhSlowPhysics physics;
  physics.setSolveMs(30);
  const auto scene = std::make_shared<PhScene3d>();
  scene->setAutoStart(false);
  PhSlowPhysics::addWorldTo(*scene);
  PhSceneRuntime runtime(scene);
  const PhStepProfile::Watch watch;
  runtime.start();
  runtime.pause();
  for (int i = 0; i < 3; ++i)
    runtime.stepOnce();
  const auto steps = runtime.profile().steps();
  ASSERT_GE(steps.size(), 3u);
  for (auto it = steps.end() - 3; it != steps.end(); ++it) {
    EXPECT_GE(it->solveMs, 30.0f);
    EXPECT_EQ(it->heldMs, 0.0f);
  }
  runtime.stop();
}

TEST(PhSceneRuntimeTest, AProfileSaysWhatTheStepsWereSpentOn) {
  auto scene = std::make_shared<PhScene3d>();
  auto *node = scene->rootNode()->addChild(std::make_unique<PhNode3d>("Wall"));
  class Heavy : public PhComponent3d {
  public:
    void onUpdate(double) override {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  };
  const auto heavy = std::make_shared<Heavy>();
  node->addComponent(heavy);
  scene->setFrameRate(PhFrameRate::Fps_60);
  PhSceneRuntime runtime(scene);
  runtime.load();
  runtime.start();
  runtime.update();
  EXPECT_TRUE(runtime.profile().steps().empty());

  const PhStepProfile::Watch watch;
  for (int i = 0; i < 3; ++i)
    runtime.update();
  const auto steps = runtime.profile().steps();
  ASSERT_EQ(steps.size(), 3u);
  EXPECT_NEAR(steps[1].frameMs, 1000.0f / 60.0f, 0.01f);
  EXPECT_GE(steps[1].ms(PhStepPart::Update), 20.0f);
  EXPECT_NEAR(steps[1].stepMs, steps[1].ms(PhStepPart::Update), 5.0f);
  const auto slow = runtime.profile().slowSteps();
  ASSERT_EQ(slow.size(), 3u);
  ASSERT_FALSE(slow[0].heaviest.empty());
  EXPECT_EQ(slow[0].heaviest[0].id, heavy->id());
  EXPECT_GE(slow[0].heaviest[0].ms(PhStepWork::Update), 20.0f);

  // While it is paused what led to that stays, and only a frame it is taken on
  // by is told of.
  runtime.pause();
  for (int i = 0; i < 5; ++i)
    runtime.update();
  EXPECT_EQ(runtime.profile().steps().back().number, steps.back().number);
  runtime.stepOnce();
  for (int i = 0; i < 5; ++i)
    runtime.update();
  const auto stepped = runtime.profile().steps(steps.back().number);
  ASSERT_EQ(stepped.size(), 1u);
  EXPECT_TRUE(stepped[0].isAlone);
  runtime.resume();
  runtime.update();
  runtime.update();
  const auto resumed = runtime.profile().steps(stepped[0].number);
  ASSERT_GE(resumed.size(), 1u);
  EXPECT_FALSE(resumed.back().isAlone);
  EXPECT_GE(resumed.back().ms(PhStepPart::Update), 20.0f);
}

// A clock the runtime cannot be told about says when, one step for each time:
// the scene's own rate is far off what it asks, either way.
TEST(PhSceneRuntimeTest, StepsOncePerRequestAndGoesBackWhenTheyStop) {
  auto scene = std::make_shared<CountingScene>();
  scene->setAutoStart(false);
  scene->setFrameRate(PhFrameRate::Fps_24);
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  runtime.start();
  runtime.setStepsOnRequest(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  runtime.runTaskSync([](PhScene &) {});

  // Faster than the scene's rate: every request a step of its own.
  size_t before = 0;
  runtime.runTaskSync([&](PhScene &) { before = scene->updates.size(); });
  constexpr int kAsked = 60;
  for (int i = 0; i < kAsked; ++i) {
    runtime.requestStep();
    std::this_thread::sleep_for(std::chrono::milliseconds(8));
  }
  size_t asked = 0;
  runtime.runTaskSync(
      [&](PhScene &) { asked = scene->updates.size() - before; });
  EXPECT_GE(asked, kAsked - 3u) << "at 24 fps this would have been ~11";
  EXPECT_LE(asked, kAsked + 1u);

  // Silence: not a wait for ever. Back on its own clock after a quarter second.
  std::this_thread::sleep_for(std::chrono::milliseconds(350));
  runtime.runTaskSync([&](PhScene &) { before = scene->updates.size(); });
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  size_t ownRate = 0;
  runtime.runTaskSync(
      [&](PhScene &) { ownRate = scene->updates.size() - before; });
  EXPECT_GE(ownRate, 5u);
  EXPECT_LE(ownRate, 16u);
  runtime.stop();
  runtime.setThreaded(false);
}

TEST(PhSceneRuntimeTest, RunsLoadUnloadOnThreadedRuntime) {
  auto scene = std::make_shared<LifecycleScene>();
  scene->setAutoStart(false);
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);
  runtime.start();

  // start() auto-loads the scene on the loop thread before running. load() and
  // unload() use runTaskSync, so they execute on that thread and refresh the
  // snapshot before returning — a deterministic checkpoint without polling.
  runtime.runTaskSync([](PhScene &) {});
  {
    auto snapshot = runtime.lifecycleSnapshot();
    EXPECT_TRUE(snapshot.loaded);
    EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Running);
  }

  // unload() on the runtime thread stops the running scene first, then unloads.
  runtime.unload();
  {
    auto snapshot = runtime.lifecycleSnapshot();
    EXPECT_FALSE(snapshot.loaded);
    EXPECT_EQ(snapshot.sceneState, PhScene::SceneState::Stopped);
  }

  runtime.setThreaded(false); // join the loop before reading counters

  EXPECT_EQ(scene->loadCount, 1); // auto-loaded once by start()
  EXPECT_EQ(scene->startCount, 1);
  EXPECT_EQ(scene->stopCount, 1); // unload() stopped the running scene
  EXPECT_EQ(scene->unloadCount, 1);
}

TEST(PhSceneRuntimeTest, ProcessesTasksBeforeEventsWithinFrame) {
  auto scene = std::make_shared<RuntimeOrderScene>();
  PhSceneRuntime runtime(scene);

  runtime.postEvent(keyEvent(40, 5));
  runtime.postTask([](PhScene &scene) {
    static_cast<RuntimeOrderScene &>(scene).taskRan = true;
  });
  runtime.update();

  EXPECT_TRUE(scene->eventSawTask);
  EXPECT_EQ(scene->sequences, (std::vector<uint64_t>{40}));
}

TEST(PhSceneRuntimeTest, ProcessesTasksBeforeEventsOnThreadedRuntime) {
  auto scene = std::make_shared<RuntimeOrderScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);
  runtime.start();

  // Posted task first, then the event: each frame drains tasks before events,
  // so the event handler must observe the task as already run.
  runtime.postTask([](PhScene &scene) {
    static_cast<RuntimeOrderScene &>(scene).taskRan = true;
  });
  runtime.postEvent(keyEvent(40, 5));

  {
    std::unique_lock lock(scene->mutex);
    ASSERT_TRUE(
        scene->eventCv.wait_for(lock, std::chrono::seconds(2), [&scene] {
          return !scene->sequences.empty();
        }));
  }
  runtime.stop();

  EXPECT_TRUE(scene->eventSawTask);
  EXPECT_EQ(scene->sequences, (std::vector<uint64_t>{40}));
}

TEST(PhSceneRuntimeTest, PublishesObjectDirectoryAfterTasks) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);

  ASSERT_TRUE(
      directoryContainsName(runtime.latestObjectDirectory(), "Initial"));

  runtime.postTask([](PhScene &scene) {
    static_cast<DirectoryScene &>(scene).object.setName("Updated");
  });
  runtime.update();

  EXPECT_TRUE(
      directoryContainsName(runtime.latestObjectDirectory(), "Updated"));
}

// A pointer that wanders over a scene that stands still: in order with what
// else there is, and no reason to draw it again.
TEST(PhSceneRuntimeTest, ALookThatChangesNothingLeavesTheSceneAtRest) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  runtime.update();
  std::vector<int> order;
  const auto rename = [&](int step, const char *name, bool tells) {
    return [&order, step, name, tells](PhScene &scene) {
      order.push_back(step);
      static_cast<DirectoryScene &>(scene).object.setName(name);
      return tells;
    };
  };

  runtime.postLook(rename(1, "Kept quiet", false));
  runtime.update();
  EXPECT_FALSE(
      directoryContainsName(runtime.latestObjectDirectory(), "Kept quiet"));

  runtime.postLook(rename(2, "Told", true));
  runtime.postLook(rename(3, "After it", false));
  runtime.postTask([&order](PhScene &) { order.push_back(4); });
  runtime.update();
  EXPECT_TRUE(
      directoryContainsName(runtime.latestObjectDirectory(), "After it"));
  EXPECT_EQ(order, (std::vector<int>{1, 2, 3, 4}));
}

// A stopped scene with live content still changes on its own (a retarget's
// `tracking`), so what it publishes follows without any edit.
TEST(PhSceneRuntimeTest, ALiveSceneRepublishesItsDirectoryWhileStopped) {
  class LiveScene : public DirectoryScene {
  public:
    bool hasLiveContent() const override { return true; }
  };
  auto scene = std::make_shared<LiveScene>();
  PhSceneRuntime runtime(scene);
  scene->object.setName("Moved");
  runtime.update();
  EXPECT_TRUE(directoryContainsName(runtime.latestObjectDirectory(), "Moved"));
}

TEST(PhSceneRuntimeTest, TaskCompletionRunsAfterObjectDirectoryPublish) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  std::mutex mutex;
  std::condition_variable cv;
  bool completed = false;
  bool completionSawUpdatedDirectory = false;
  runtime.postTask([](PhScene &runtimeScene) {
    static_cast<DirectoryScene &>(runtimeScene).object.setName("Updated");
  });
  // Mirrors an editor refresh barrier queued immediately after its mutation.
  runtime.postTask([](PhScene &) {},
                   [&]() {
                     const bool updated = directoryContainsName(
                         runtime.latestObjectDirectory(), "Updated");
                     {
                       std::lock_guard lock(mutex);
                       completionSawUpdatedDirectory = updated;
                       completed = true;
                     }
                     cv.notify_all();
                   });

  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(2),
                            [&completed] { return completed; }));
  }
  runtime.setThreaded(false);

  EXPECT_TRUE(completionSawUpdatedDirectory);
}

TEST(PhSceneRuntimeTest, PropertyEditSessionCoalescesWithinRuntimeTaskOrder) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  PhCommandServer commands;
  ASSERT_TRUE(commands.initialize());

  auto setNameEdit = [](std::string value) {
    return [value = std::move(value)](
               PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
      auto &directoryScene = static_cast<DirectoryScene &>(runtimeScene);
      return PhScenePropertyEdit{PhRef<PhObject>(&directoryScene.object),
                                 "name", PhVariant(value)};
    };
  };

  constexpr uint64_t sessionId = 42;
  runtime.beginPropertyEdit(sessionId);
  runtime.postPropertyEdit(sessionId, setNameEdit("First"), &commands);
  runtime.postPropertyEdit(sessionId, setNameEdit("Second"), &commands);
  runtime.endPropertyEdit(sessionId, &commands);
  runtime.update();

  EXPECT_EQ(scene->object.name(), "Second");
  ASSERT_TRUE(commands.canUndo());

  commands.undo();
  EXPECT_EQ(scene->object.name(), "Initial");

  commands.redo();
  EXPECT_EQ(scene->object.name(), "Second");
}

// The same row of every selected object, as one step to undo: discrete, and
// as a gesture that reaches each of them over and over.
TEST(PhSceneRuntimeTest, EditsOnSeveralObjectsAreOneStep) {
  auto scene = std::make_shared<PhScene3d>();
  auto *a = scene->createNode("A");
  auto *b = scene->createNode("B");
  PhSceneRuntime runtime(scene);
  PhCommandServer commands;
  ASSERT_TRUE(commands.initialize());

  auto rename = [&](std::string value) {
    return [a, b, value](PhScene &) {
      return std::vector<PhScenePropertyEdit>{
          {PhRef<PhObject>(a), "name", PhVariant(value)},
          {PhRef<PhObject>(b), "name", PhVariant(value)}};
    };
  };

  runtime.postPropertyEdits(0, rename("Once"), &commands);
  runtime.update();
  EXPECT_EQ(a->name(), "Once");
  EXPECT_EQ(b->name(), "Once");
  commands.undo();
  EXPECT_EQ(a->name(), "A");
  EXPECT_EQ(b->name(), "B");

  constexpr uint64_t sessionId = 7;
  runtime.beginPropertyEdit(sessionId);
  runtime.postPropertyEdits(sessionId, rename("Drag 1"), &commands);
  runtime.postPropertyEdits(sessionId, rename("Drag 2"), &commands);
  runtime.endPropertyEdit(sessionId, &commands);
  runtime.update();
  EXPECT_EQ(a->name(), "Drag 2");
  EXPECT_EQ(b->name(), "Drag 2");
  commands.undo();
  EXPECT_EQ(a->name(), "A") << "back to where the gesture began";
  EXPECT_EQ(b->name(), "B");
  EXPECT_FALSE(commands.canUndo()) << "nothing left: it was one step";
}

TEST(PhSceneRuntimeTest, PostPropertyEditResolvesTargetInsideRuntimeTask) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  PhCommandServer commands;
  ASSERT_TRUE(commands.initialize());

  runtime.postPropertyEdit(
      0,
      [](PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
        auto &directoryScene = static_cast<DirectoryScene &>(runtimeScene);
        return PhScenePropertyEdit{PhRef<PhObject>(&directoryScene.object),
                                   "name",
                                   PhVariant(std::string("RuntimeResolved"))};
      },
      &commands);
  runtime.update();

  EXPECT_EQ(scene->object.name(), "RuntimeResolved");
  ASSERT_TRUE(commands.canUndo());

  commands.undo();
  EXPECT_EQ(scene->object.name(), "Initial");

  commands.redo();
  EXPECT_EQ(scene->object.name(), "RuntimeResolved");
}

TEST(PhSceneRuntimeTest, PropertyEditSessionCoalescesUnderThreadedRuntime) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  PhCommandServer commands;
  ASSERT_TRUE(commands.initialize());
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);
  runtime.start();

  auto setNameEdit = [](std::string value) {
    return [value = std::move(value)](
               PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
      auto &directoryScene = static_cast<DirectoryScene &>(runtimeScene);
      return PhScenePropertyEdit{PhRef<PhObject>(&directoryScene.object),
                                 "name", PhVariant(value)};
    };
  };

  constexpr uint64_t sessionId = 7;
  runtime.beginPropertyEdit(sessionId);
  runtime.postPropertyEdit(sessionId, setNameEdit("First"), &commands);
  runtime.postPropertyEdit(sessionId, setNameEdit("Second"), &commands);
  runtime.endPropertyEdit(sessionId, &commands);

  // FIFO drain: runTaskSync completes only after the queued edits above run on
  // the runtime thread, giving a deterministic checkpoint without sleeping.
  runtime.runTaskSync([](PhScene &) {});
  runtime.stop();

  EXPECT_EQ(scene->object.name(), "Second");
  ASSERT_TRUE(commands.canUndo());

  commands.undo();
  EXPECT_EQ(scene->object.name(), "Initial");

  commands.redo();
  EXPECT_EQ(scene->object.name(), "Second");
}

TEST(PhSceneRuntimeTest, DiscretePropertyEditUnderThreadedRuntimeIsUndoable) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  PhCommandServer commands;
  ASSERT_TRUE(commands.initialize());
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);
  runtime.start();

  // sessionId 0 => discrete edit: a single command emitted from the runtime
  // thread, with no surrounding begin/end gesture.
  runtime.postPropertyEdit(
      0,
      [](PhScene &runtimeScene) -> std::optional<PhScenePropertyEdit> {
        auto &directoryScene = static_cast<DirectoryScene &>(runtimeScene);
        return PhScenePropertyEdit{PhRef<PhObject>(&directoryScene.object),
                                   "name",
                                   PhVariant(std::string("ThreadedDiscrete"))};
      },
      &commands);

  // FIFO drain: the edit above is enqueued before this sync task.
  runtime.runTaskSync([](PhScene &) {});
  runtime.stop();

  EXPECT_EQ(scene->object.name(), "ThreadedDiscrete");
  ASSERT_TRUE(commands.canUndo());

  commands.undo();
  EXPECT_EQ(scene->object.name(), "Initial");

  commands.redo();
  EXPECT_EQ(scene->object.name(), "ThreadedDiscrete");
}

TEST(PhSceneRuntimeTest, StopStopsSceneStartedOutsideRuntime) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);

  scene->start();
  ASSERT_EQ(scene->sceneState(), PhScene::SceneState::Running);

  runtime.stop();

  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);
}

TEST(PhSceneRuntimeTest, DedicatedRuntimeOwnsTaskExecution) {
  auto scene = std::make_shared<RecordingScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);
  std::mutex mutex;
  std::condition_variable cv;
  std::thread::id taskThread;
  bool completed = false;

  const auto callerThread = std::this_thread::get_id();
  runtime.start();
  runtime.postTask([&](PhScene &) {
    {
      std::lock_guard lock(mutex);
      taskThread = std::this_thread::get_id();
      completed = true;
    }
    cv.notify_all();
  });

  {
    std::unique_lock lock(mutex);
    ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(2),
                            [&completed] { return completed; }));
  }
  runtime.stop();

  EXPECT_NE(taskThread, callerThread);
}

TEST(PhSceneRuntimeTest, DedicatedRuntimePublishesObjectDirectory) {
  auto scene = std::make_shared<DirectoryScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  const auto callerThread = std::this_thread::get_id();
  runtime.start();
  runtime.postTask([](PhScene &scene) {
    static_cast<DirectoryScene &>(scene).object.setName("Threaded");
  });

  std::shared_ptr<const PhSceneObjectDirectory> directory;
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    directory = runtime.latestObjectDirectory();
    if (directoryContainsName(directory, "Threaded"))
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }

  std::thread::id collectThread;
  {
    std::lock_guard lock(scene->collectMutex);
    collectThread = scene->collectThread;
  }
  runtime.stop();

  ASSERT_TRUE(directoryContainsName(directory, "Threaded"));
  EXPECT_NE(collectThread, callerThread);
}

TEST(PhSceneServerTest, ResolvesRuntimeBySceneId) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<RecordingScene>();
  ASSERT_TRUE(server.registerScene("main", scene));

  auto runtime = server.findRuntimeForSceneId(scene->id());

  ASSERT_TRUE(runtime);
  EXPECT_EQ(runtime, server.findRuntimeForSceneId(scene->id()));
  EXPECT_EQ(server.getSceneId("main"), scene->id());
  EXPECT_EQ(server.getSceneId("missing-scene-name"), "");
  EXPECT_EQ(server.getSceneId({}), "");
  auto infos = server.sceneInfos();
  ASSERT_EQ(infos.size(), 1u);
  EXPECT_EQ(infos[0].name, "main");
  EXPECT_EQ(infos[0].id, scene->id());
  EXPECT_EQ(infos[0].type, PhScene::SceneType::Custom);
  EXPECT_EQ(infos[0].state, PhScene::SceneState::Stopped);
  EXPECT_FALSE(infos[0].loaded);
  EXPECT_TRUE(infos[0].hasRuntime);
  EXPECT_TRUE(server.hasSceneId(scene->id()));
  EXPECT_FALSE(server.hasSceneId("missing-scene-id"));
  EXPECT_FALSE(server.hasSceneId({}));
  EXPECT_EQ(server.findRuntimeForSceneId("missing-scene-id"), nullptr);
  EXPECT_EQ(server.findRuntimeForSceneId({}), nullptr);
  ASSERT_TRUE(server.findSceneTypeForId(scene->id()).has_value());
  EXPECT_EQ(*server.findSceneTypeForId(scene->id()),
            PhScene::SceneType::Custom);
  EXPECT_EQ(server.findSceneTypeForId("missing-scene-id"), std::nullopt);
  ASSERT_TRUE(server.findSceneStateForId(scene->id()).has_value());
  EXPECT_EQ(*server.findSceneStateForId(scene->id()),
            PhScene::SceneState::Stopped);
  runtime->load();
  infos = server.sceneInfos();
  ASSERT_EQ(infos.size(), 1u);
  EXPECT_TRUE(infos[0].loaded);
  runtime->start();
  EXPECT_EQ(*server.findSceneStateForId(scene->id()),
            PhScene::SceneState::Running);
  runtime->pause();
  EXPECT_EQ(*server.findSceneStateForId(scene->id()),
            PhScene::SceneState::Paused);
  runtime->unload();
  infos = server.sceneInfos();
  ASSERT_EQ(infos.size(), 1u);
  EXPECT_FALSE(infos[0].loaded);
  EXPECT_EQ(infos[0].state, PhScene::SceneState::Stopped);
  EXPECT_EQ(server.findSceneStateForId("missing-scene-id"), std::nullopt);
}

TEST(PhSceneServerTest, RunsLifecycleBySceneId) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<LifecycleScene>();
  const std::string sceneId = scene->id();
  ASSERT_TRUE(server.registerScene("main", scene));

  EXPECT_FALSE(server.loadScene({}));
  EXPECT_FALSE(server.loadScene("missing-scene-id"));

  EXPECT_TRUE(server.loadScene(sceneId));
  EXPECT_TRUE(scene->isLoaded());
  EXPECT_EQ(scene->loadCount, 1);

  EXPECT_TRUE(server.startScene(sceneId));
  EXPECT_TRUE(scene->isRunning());
  EXPECT_EQ(scene->startCount, 1);

  EXPECT_TRUE(server.pauseScene(sceneId));
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Paused);
  EXPECT_EQ(scene->pauseCount, 1);

  EXPECT_TRUE(server.resumeScene(sceneId));
  EXPECT_TRUE(scene->isRunning());
  EXPECT_EQ(scene->resumeCount, 1);

  EXPECT_TRUE(server.stepScene(sceneId));
  EXPECT_EQ(scene->updateCount, 1);

  EXPECT_TRUE(server.unloadScene(sceneId));
  EXPECT_FALSE(scene->isLoaded());
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);
  EXPECT_EQ(scene->stopCount, 1);
  EXPECT_EQ(scene->unloadCount, 1);

  EXPECT_FALSE(server.unloadScene("missing-scene-id"));
}

TEST(PhSceneServerTest, RunsBulkLifecycleThroughRuntimes) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto autoScene = std::make_shared<LifecycleScene>();
  auto manualScene = std::make_shared<LifecycleScene>();
  manualScene->setAutoStart(false);
  ASSERT_TRUE(server.registerScene("auto", autoScene));
  ASSERT_TRUE(server.registerScene("manual", manualScene));

  server.loadAllScenes();
  EXPECT_TRUE(autoScene->isLoaded());
  EXPECT_TRUE(manualScene->isLoaded());
  EXPECT_EQ(autoScene->loadCount, 1);
  EXPECT_EQ(manualScene->loadCount, 1);

  server.startAllScenes();
  EXPECT_TRUE(autoScene->isRunning());
  EXPECT_EQ(manualScene->sceneState(), PhScene::SceneState::Stopped);
  EXPECT_EQ(autoScene->startCount, 1);
  EXPECT_EQ(manualScene->startCount, 0);

  ASSERT_TRUE(server.startScene(manualScene->id()));
  server.pauseAllScenes();
  EXPECT_EQ(autoScene->sceneState(), PhScene::SceneState::Paused);
  EXPECT_EQ(manualScene->sceneState(), PhScene::SceneState::Paused);

  server.resumeAllScenes();
  EXPECT_TRUE(autoScene->isRunning());
  EXPECT_TRUE(manualScene->isRunning());

  server.updateRuntimes();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  server.updateRuntimes();
  EXPECT_GE(autoScene->updateCount, 1);
  EXPECT_GE(manualScene->updateCount, 1);

  server.stopAllScenes();
  EXPECT_EQ(autoScene->sceneState(), PhScene::SceneState::Stopped);
  EXPECT_EQ(manualScene->sceneState(), PhScene::SceneState::Stopped);

  server.unloadAllScenes();
  EXPECT_FALSE(autoScene->isLoaded());
  EXPECT_FALSE(manualScene->isLoaded());
}

TEST(PhSceneServerTest, ShutdownAllRuntimesJoinsThreadedScenes) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<LifecycleScene>();
  ASSERT_TRUE(server.registerScene("threaded", scene));
  auto runtime = server.findRuntimeForSceneId(scene->id());
  ASSERT_TRUE(runtime);
  runtime->setThreaded(true);
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(240.0f);

  ASSERT_TRUE(server.startScene(scene->id()));
  ASSERT_TRUE(runtime->runTaskSync([](PhScene &) {}));
  ASSERT_TRUE(runtime->isThreaded());
  EXPECT_EQ(runtime->lifecycleSnapshot().sceneState,
            PhScene::SceneState::Running);

  server.shutdownAllRuntimes();

  EXPECT_FALSE(runtime->isThreaded());
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);
  EXPECT_EQ(runtime->lifecycleSnapshot().sceneState,
            PhScene::SceneState::Stopped);

  server.unloadAllScenes();
  EXPECT_FALSE(scene->isLoaded());
}

TEST(PhSceneServerTest, RenameScenePreservesRuntimeAndLifecycleState) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<LifecycleScene>();
  const std::string sceneId = scene->id();
  ASSERT_TRUE(server.registerScene("old", scene));
  auto runtime = server.findRuntimeForSceneId(sceneId);
  ASSERT_TRUE(runtime);

  ASSERT_TRUE(server.loadScene(sceneId));
  ASSERT_TRUE(server.startScene(sceneId));

  EXPECT_TRUE(server.renameScene("old", "new"));
  EXPECT_EQ(server.getSceneId("old"), "");
  EXPECT_EQ(server.getSceneId("new"), sceneId);
  EXPECT_EQ(server.findRuntimeForSceneId(sceneId), runtime);
  EXPECT_TRUE(scene->isLoaded());
  EXPECT_TRUE(scene->isRunning());
  EXPECT_EQ(scene->unloadCount, 0);
  EXPECT_EQ(scene->stopCount, 0);

  EXPECT_FALSE(server.renameScene("missing", "other"));
  EXPECT_FALSE(server.renameScene("new", "new"));
}

TEST(PhSceneServerTest, FindsRegisteredSceneRuntimeForObjectId) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<DirectoryScene>();
  const std::string objectId = scene->object.id();
  ASSERT_TRUE(server.registerScene("directory", scene));
  {
    std::lock_guard lock(scene->collectMutex);
    scene->collectThread = {};
  }

  auto runtime = server.findRuntimeForObject(objectId);
  std::thread::id collectThread;
  {
    std::lock_guard lock(scene->collectMutex);
    collectThread = scene->collectThread;
  }

  EXPECT_EQ(runtime, server.findRuntimeForSceneId(scene->id()));
  EXPECT_EQ(collectThread, std::thread::id{});
  EXPECT_EQ(server.findRuntimeForObject("missing-object-id"), nullptr);
}

TEST(PhSceneServerTest, FindsThreadedSceneRuntimeByDirectoryOnly) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<DirectoryScene>();
  const std::string objectId = scene->object.id();
  ASSERT_TRUE(server.registerScene("directory", scene));
  auto runtime = server.findRuntimeForSceneId(scene->id());
  ASSERT_TRUE(runtime);
  runtime->setThreaded(true);

  auto foundRuntime = server.findRuntimeForObject(objectId);

  EXPECT_EQ(foundRuntime, runtime);
}

TEST(PhEventServerTest, PostEventTargetsOnlyTheOwningMailbox) {
  PhEventServer server;
  PhObject firstOwner;
  PhObject secondOwner;
  PhEventQueue firstQueue;
  PhEventQueue secondQueue;
  int subscriberCalls = 0;

  server.registerQueue(&firstOwner, &firstQueue);
  server.registerQueue(&secondOwner, &secondQueue);
  server.subscribe<PhMouseMoveEvent>(
      [&subscriberCalls](const PhMouseMoveEvent &) { ++subscriberCalls; });

  server.postEvent(&firstOwner, keyEvent(0, 5));

  std::vector<PhEventEnvelope> firstEvents;
  std::vector<PhEventEnvelope> secondEvents;
  firstQueue.drain([&firstEvents](const PhEventEnvelope &event) {
    firstEvents.push_back(event);
  });
  secondQueue.drain([&secondEvents](const PhEventEnvelope &event) {
    secondEvents.push_back(event);
  });

  ASSERT_EQ(firstEvents.size(), 1);
  EXPECT_TRUE(secondEvents.empty());
  EXPECT_EQ(subscriberCalls, 0);
  EXPECT_NE(firstEvents.front().sequence, 0);
  EXPECT_NE(firstEvents.front().timestampNs, 0);
  EXPECT_EQ(firstEvents.front().source, PhEventSource::Qt);
  EXPECT_EQ(firstEvents.front().target.kind, PhEventTargetKind::Viewport);
  EXPECT_EQ(firstEvents.front().target.viewportId, 7);
}

TEST(PhEventServerTest, PostEventBroadcastsToAllMailboxes) {
  PhEventServer server;
  PhObject firstOwner;
  PhObject secondOwner;
  PhEventQueue firstQueue;
  PhEventQueue secondQueue;

  server.registerQueue(&firstOwner, &firstQueue);
  server.registerQueue(&secondOwner, &secondQueue);
  server.postEvent(keyEvent(0, 6));

  size_t firstCount = 0;
  size_t secondCount = 0;
  firstQueue.drain([&firstCount](const PhEventEnvelope &) { ++firstCount; });
  secondQueue.drain([&secondCount](const PhEventEnvelope &) { ++secondCount; });

  EXPECT_EQ(firstCount, 1);
  EXPECT_EQ(secondCount, 1);
}

TEST(PhEventServerTest, ReplacingOwnerMailboxKeepsNewRegistration) {
  PhEventServer server;
  PhObject owner;
  PhEventQueue oldQueue;
  PhEventQueue newQueue;

  server.registerQueue(&owner, &oldQueue);
  server.registerQueue(&owner, &newQueue);
  server.unregisterQueue(&owner, &oldQueue);
  server.postEvent(&owner, keyEvent(0, 7));

  size_t oldCount = 0;
  size_t newCount = 0;
  oldQueue.drain([&oldCount](const PhEventEnvelope &) { ++oldCount; });
  newQueue.drain([&newCount](const PhEventEnvelope &) { ++newCount; });

  EXPECT_EQ(oldCount, 0);
  EXPECT_EQ(newCount, 1);
}

// ============================================================================
// Play session: stopping rewinds the scene to its pre-play state
// ============================================================================

TEST(PhSceneRuntimePlayTest, StopRestoresPrePlayState) {
  auto scene = std::make_shared<PhScene3d>();
  auto *node = scene->createNode("Body");
  node->transform().setPosition({0.0f, 5.0f, 0.0f});

  PhSceneRuntime runtime(scene);
  runtime.start();

  // Stand in for a physics write-back landing during play.
  node->transform().setPosition({0.0f, -1.0f, 0.0f});

  runtime.stop();

  // Restored in place: the node the editor is pointing at is still the one
  // here.
  ASSERT_EQ(scene->rootNode()->childCount(), 1u);
  EXPECT_EQ(scene->rootNode()->getChild(0), node);
  EXPECT_NEAR(node->transform().position().y(), 5.0f, 1e-5f);
}

TEST(PhSceneRuntimePlayTest, PauseAndResumeKeepTheBaseline) {
  auto scene = std::make_shared<PhScene3d>();
  auto *node = scene->createNode("Body");
  node->transform().setPosition({0.0f, 5.0f, 0.0f});

  PhSceneRuntime runtime(scene);
  runtime.start();
  node->transform().setPosition({0.0f, 1.0f, 0.0f});

  // Resuming must not re-capture mid-simulation state as the new baseline.
  runtime.pause();
  runtime.resume();
  node->transform().setPosition({0.0f, -3.0f, 0.0f});
  runtime.stop();

  EXPECT_NEAR(node->transform().position().y(), 5.0f, 1e-5f);
}

TEST(PhSceneRuntimePlayTest, ReplayRestoresToTheSameBaseline) {
  auto scene = std::make_shared<PhScene3d>();
  auto *node = scene->createNode("Body");
  node->transform().setPosition({0.0f, 5.0f, 0.0f});

  PhSceneRuntime runtime(scene);
  for (int i = 0; i < 3; ++i) {
    runtime.start();
    node->transform().setPosition({0.0f, static_cast<float>(-i), 0.0f});
    runtime.stop();
    EXPECT_NEAR(node->transform().position().y(), 5.0f, 1e-5f);
  }
}

// ============================================================================
// Play-state controls are synchronous
// ============================================================================

TEST(PhSceneRuntimePlayTest, ThreadedControlsApplyBeforeReturning) {
  // The editor reads play state back the instant it asks for a change (to
  // redraw its transport buttons, and to decide whether pause applies), so a
  // threaded runtime must not merely queue the control.
  auto scene = std::make_shared<PhScene3d>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);

  runtime.start();
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Running);
  EXPECT_EQ(runtime.lifecycleSnapshot().sceneState,
            PhScene::SceneState::Running);

  runtime.pause();
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Paused);

  runtime.resume();
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Running);

  runtime.stop();
  EXPECT_EQ(scene->sceneState(), PhScene::SceneState::Stopped);

  runtime.setThreaded(false);
}

namespace {

class TickCountingScene : public PhScene {
public:
  TickCountingScene() : PhScene(SceneType::Custom) {}
  std::atomic<int> ticks{0};
  void onSceneUpdate(double) override { ++ticks; }
};

} // namespace

TEST(PhSceneRuntimePlayTest, StepAdvancesOneTickWhilePaused) {
  auto scene = std::make_shared<TickCountingScene>();
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);

  runtime.start();
  runtime.pause();
  const int atPause = scene->ticks.load();

  // A paused scene is frozen, so nothing advances on its own...
  std::this_thread::sleep_for(std::chrono::milliseconds(120));
  ASSERT_EQ(scene->ticks.load(), atPause);

  // ...but the frame-by-frame transport still moves it exactly one tick.
  runtime.stepOnce();
  EXPECT_EQ(scene->ticks.load(), atPause + 1);
  runtime.stepOnce();
  EXPECT_EQ(scene->ticks.load(), atPause + 2);

  runtime.stop();
  runtime.setThreaded(false);
}

// An NTSC rate is 1000/1001 of an integer one, and the nearest double is a
// different rate: declare 59.94 to a device that runs at 60000/1001 and the two
// part company by a frame every quarter of an hour. So the ratio is what
// travels, and this pins that it survives the trip out of the scene.
TEST(PhFrameRateTest, NtscRatesKeepTheirExactRatio) {
  EXPECT_EQ(phFrameRateToRatio(PhFrameRate::Fps_5994, 0.0f).numerator, 60000);
  EXPECT_EQ(phFrameRateToRatio(PhFrameRate::Fps_5994, 0.0f).denominator, 1001);
  EXPECT_EQ(phFrameRateToRatio(PhFrameRate::Fps_2997, 0.0f).numerator, 30000);
  EXPECT_EQ(phFrameRateToRatio(PhFrameRate::Fps_2997, 0.0f).denominator, 1001);
  // 59.94 is not 60000/1001, which is the whole reason the ratio exists.
  EXPECT_NE(phFrameRateToRatio(PhFrameRate::Fps_5994, 0.0f).toFps(), 59.94);

  // Integer rates say themselves.
  EXPECT_EQ(phFrameRateToRatio(PhFrameRate::Fps_60, 0.0f).numerator, 60);
  EXPECT_EQ(phFrameRateToRatio(PhFrameRate::Fps_60, 0.0f).denominator, 1);

  // One table: the float is derived from the ratio, so the two cannot disagree.
  for (const PhFrameRate rate :
       {PhFrameRate::Fps_2398, PhFrameRate::Fps_25, PhFrameRate::Fps_2997,
        PhFrameRate::Fps_5994, PhFrameRate::Fps_120})
    EXPECT_FLOAT_EQ(phFrameRateToFps(rate, 0.0f),
                    static_cast<float>(phFrameRateToRatio(rate, 0.0f).toFps()));

  // A rate somebody typed has no exact form; thousandths, and honest about it.
  const PhFrameRatio custom =
      phFrameRateToRatio(PhFrameRate::Fps_Custom, 12.5f);
  EXPECT_EQ(custom.numerator, 12500);
  EXPECT_EQ(custom.denominator, 1000);
}

// The runtime publishes the rate for outputs to read from their own thread, and
// it has to be the ratio all the way -- not a float that gets turned back.
TEST(PhFrameRateTest, TheRuntimePublishesTheRatioNotANumber) {
  auto scene = std::make_shared<PhScene3d>();
  scene->setFrameRate(PhFrameRate::Fps_5994);
  PhSceneRuntime runtime(scene);

  runtime.update(); // non-threaded: this call publishes
  const PhFrameRatio ratio = runtime.targetFrameRatio();
  EXPECT_EQ(ratio.numerator, 60000);
  EXPECT_EQ(ratio.denominator, 1001);
}

// Which runtime owns an object cannot be answered from the published snapshot
// alone: a node created a moment ago is not in it yet, and answering "nobody"
// sends the next call to that node onto the caller's thread -- into a scene the
// runtime is stepping.
TEST(PhSceneServerOwnership, FindsTheRuntimeOfSomethingJustCreated) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<PhScene3d>();
  ASSERT_TRUE(server.registerScene("scenes/ownership.scene", scene));
  const std::string sceneId = server.getSceneId("scenes/ownership.scene");
  ASSERT_FALSE(sceneId.empty());
  auto runtime = server.findRuntimeForSceneId(sceneId);
  ASSERT_NE(runtime, nullptr);

  // The scene itself: where "create a node" is called.
  EXPECT_EQ(server.findRuntimeForObject(sceneId), runtime);

  PhNode3d *node = scene->createNode("Fresh");
  ASSERT_NE(node, nullptr);
  auto component = std::make_shared<PhComponent3d>();
  node->addComponent(component);

  // The published snapshot does not know about it yet: that is the point.
  const auto directory = runtime->latestObjectDirectory();
  ASSERT_TRUE(!directory || !directory->findObject(node->id()));
  EXPECT_EQ(server.findRuntimeForObject(node->id()), runtime);
  EXPECT_EQ(server.findRuntimeForObject(component->id()), runtime);
  EXPECT_EQ(server.findRuntimeForObject(scene->rootNode()->id()), runtime);

  // An object of no scene still belongs to no runtime.
  auto orphan = std::make_unique<PhNode3d>("Orphan");
  EXPECT_EQ(server.findRuntimeForObject(orphan->id()), nullptr);
  EXPECT_EQ(server.findRuntimeForObject("no-such-id"), nullptr);

  server.unregisterScene("scenes/ownership.scene");
}

// Code on another thread -- a script run from the editor, a remote tool --
// reaches a scene object through phRunWhereOwned. The call runs on the scene's
// own thread, and is taken as it arrives rather than at the next frame.
TEST(PhSceneServerOwnership, CarriesACallToTheThreadThatOwnsTheObject) {
  PhSceneServer server;
  ASSERT_TRUE(server.initialize());

  auto scene = std::make_shared<PhScene3d>();
  // Slow enough that waiting for the next frame per call would show.
  scene->setFrameRate(PhFrameRate::Fps_Custom);
  scene->setCustomFrameRate(4.0f);
  ASSERT_TRUE(server.registerScene("scenes/affinity.scene", scene));
  auto runtime =
      server.findRuntimeForSceneId(server.getSceneId("scenes/affinity.scene"));
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhNode3d *node = nullptr;
  runtime->runTaskSync([&](PhScene &) { node = scene->createNode("Owned"); });
  ASSERT_NE(node, nullptr);

  const auto caller = std::this_thread::get_id();
  constexpr int kCalls = 20;
  int onOwner = 0;
  const auto started = std::chrono::steady_clock::now();
  for (int i = 0; i < kCalls; ++i)
    phRunWhereOwned(node, [&, i] {
      onOwner += std::this_thread::get_id() != caller ? 1 : 0;
      node->setName("Owned " + std::to_string(i));
    });
  const auto elapsed = std::chrono::steady_clock::now() - started;
  EXPECT_EQ(onOwner, kCalls);
  // A frame per call would be five seconds at 4fps.
  EXPECT_LT(elapsed, std::chrono::seconds(2));

  std::string name;
  phRunWhereOwned(node, [&] { name = node->name(); });
  EXPECT_EQ(name, "Owned 19");

  // Thrown on the scene's thread, caught on this one.
  EXPECT_THROW(
      phRunWhereOwned(node, [] { throw std::runtime_error("refused"); }),
      std::runtime_error);

  // Nothing owns a node that is in no scene: it runs where it is.
  auto loose = std::make_unique<PhNode3d>("Loose");
  std::thread::id ranOn;
  phRunWhereOwned(loose.get(), [&] { ranOn = std::this_thread::get_id(); });
  EXPECT_EQ(ranOn, caller);

  runtime->setThreaded(false);
  server.unregisterScene("scenes/affinity.scene");
}

// ============================================================================
// A tracker's samples step a scene
// ============================================================================

namespace {

class StepTracker : public PhSensorSourceResource {
public:
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", 64);
  StepTracker() { setSensors({pose}); }
  void offer(std::vector<std::shared_ptr<PhSensor>> sensors) {
    setSensors(std::move(sensors));
  }
  void sample() {
    PhPoseFrame frame;
    frame.stamp.hostTimeNs = PhHostClock::now();
    pose->publish(frame);
  }
};

// Counts the scene's steps: the content pass runs once in each.
class StepCounter : public PhComponent3d {
public:
  std::atomic<int> steps{0};
  void lateUpdateContent() override { ++steps; }
};

// Steps taken while `samples` arrive `periodMs` apart.
int stepsWhile(const std::shared_ptr<PhScene3d> &scene, StepCounter *counter,
               StepTracker &tracker, int samples, int periodMs) {
  PhSceneRuntime runtime(scene);
  runtime.setThreaded(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const int before = counter->steps;
  for (int i = 0; i < samples; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(periodMs));
    tracker.sample();
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(periodMs / 2));
  const int stepped = counter->steps - before;
  runtime.setThreaded(false);
  return stepped;
}

} // namespace

TEST(PhSceneRuntimeStepTest, ATrackersSamplesStepTheScene) {
  auto scene = std::make_shared<PhScene3d>();
  scene->setFrameRate(PhFrameRate::Fps_24);
  auto counting = std::make_shared<StepCounter>();
  StepCounter *counter = counting.get();
  scene->createNode("Counter")->addComponent(counting);
  auto tracker = std::make_shared<StepTracker>();
  scene->setStepDevice(PhRef<PhSensorSourceResource>(tracker));
  scene->load();
  EXPECT_TRUE(tracker->isEnabled()) << "held open while the scene is";
  EXPECT_TRUE(scene->hasStepSource());

  // 40 samples at 100 Hz, four times the scene's own rate.
  const int stepped = stepsWhile(scene, counter, *tracker, 40, 10);
  EXPECT_GE(stepped, 36);
  EXPECT_LE(stepped, 44);

  scene->unload();
  EXPECT_FALSE(tracker->isEnabled());
}

TEST(PhSceneRuntimeStepTest, WithoutOneTheSceneKeepsItsOwnRate) {
  auto scene = std::make_shared<PhScene3d>();
  scene->setFrameRate(PhFrameRate::Fps_24);
  auto counting = std::make_shared<StepCounter>();
  StepCounter *counter = counting.get();
  scene->createNode("Counter")->addComponent(counting);
  StepTracker tracker;
  scene->load();
  // 0.4 s: about ten steps at 24 fps, not forty.
  const int stepped = stepsWhile(scene, counter, tracker, 40, 10);
  EXPECT_GE(stepped, 6);
  EXPECT_LE(stepped, 14);
  scene->unload();
}

TEST(PhSceneRuntimeStepTest, AQuietTrackerLeavesTheSceneToItsOwnClock) {
  auto scene = std::make_shared<PhScene3d>();
  scene->setFrameRate(PhFrameRate::Fps_24);
  auto counting = std::make_shared<StepCounter>();
  StepCounter *counter = counting.get();
  scene->createNode("Counter")->addComponent(counting);
  auto tracker = std::make_shared<StepTracker>();
  scene->setStepDevice(PhRef<PhSensorSourceResource>(tracker));
  scene->load();
  // No sample for 0.6 s: the scene does not wait for one.
  const int stepped = stepsWhile(scene, counter, *tracker, 1, 600);
  EXPECT_GE(stepped, 6);
  scene->unload();
}

TEST(PhSceneRuntimeStepTest, TheStepSensorChoosesAmongTheDevicesSensors) {
  auto scene = std::make_shared<PhScene3d>();
  auto tracker = std::make_shared<StepTracker>();
  auto other = std::make_shared<PhPoseSensor>("Other", 8);
  tracker->offer({tracker->pose, other});
  scene->setStepDevice(PhRef<PhSensorSourceResource>(tracker));
  EXPECT_EQ(scene->stepSensorOptions(), "Pose/Pose\nPose/Other");
  tracker->sample();
  EXPECT_EQ(scene->stepSourceCount(), 1u);
  scene->setStepSensor("Pose/Other");
  EXPECT_EQ(scene->stepSourceCount(), 0u);
}

// The outputs' presentation sleeps until a scene publishes a frame: the frame
// ends the wait at once, and a stop ends it too (or the thread could not be
// joined until the wait ran out).
TEST(PhSceneBoardTest, AFrameOrAStopEndsTheWaitForOne) {
  using Clock = std::chrono::steady_clock;
  const auto farOff = Clock::now() + std::chrono::seconds(10);

  const uint64_t seen = PhSceneBoard::frameCount();
  std::thread publisher([] {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    PhSceneBoard::framePublished();
  });
  const auto before = Clock::now();
  PhSceneBoard::waitForFrame(seen, farOff, {});
  publisher.join();
  EXPECT_LT(Clock::now() - before, std::chrono::seconds(5));
  EXPECT_GT(PhSceneBoard::frameCount(), seen);

  std::stop_source stop;
  std::thread stopper([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    stop.request_stop();
  });
  const auto stopping = Clock::now();
  PhSceneBoard::waitForFrame(PhSceneBoard::frameCount(), farOff,
                             stop.get_token());
  stopper.join();
  EXPECT_LT(Clock::now() - stopping, std::chrono::seconds(5));
}
