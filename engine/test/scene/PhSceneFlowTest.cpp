#include <PhEngine.hpp>
#include <animation/PhTimeline.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhShowClock.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhOutputBindings.hpp>
#include <output/PhOutputServer.hpp>
#include <output/PhOutputTarget.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/control/PhControlPanelResource.hpp>
#include <resource/output/PhOutputResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneFlowJournal.hpp>
#include <scene/PhScenePanelFlows.hpp>
#include <scene/PhScenePlayer.hpp>
#include <scene/PhSceneProgram.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/PhSceneWiring.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/composite/components/PhSceneInputLayerComponent.hpp>
#include <scene/graph/PhSceneFlow.hpp>
#include <scene/graph/nodes/states/PhFlowSceneNode.hpp>
#include <scene/graph/nodes/states/PhSceneFlowNodes.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using State = PhScene::SceneState;

// A project with three scenes and a Scene Flow, played by the engine as the
// runtime does.
class PhSceneFlowTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    oldAssetsRoot = PhFilePath::assetsRoot();
    // One per test: ctest runs each in a process of its own, side by side.
    root = fs::temp_directory_path() /
           (std::string("PhSceneFlowTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root / "phantom.toml")),
              nullptr);
    for (const char *name : {"One", "Two", "Three"})
      ASSERT_TRUE(assets.createAsset("Scene3d", path(name)));
    ASSERT_TRUE(assets.createAsset("SceneFlow", path("Flow")));
    flowId = scenes.openSceneAsset(path("Flow"));
    ASSERT_FALSE(flowId.empty());
  }

  void TearDown() override {
    engine.closeProject();
    PhFilePath::setAssetsRoot(oldAssetsRoot);
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }

  std::string path(const std::string &name) const {
    return PhFilePath::toUtf8(root / "assets" / (name + ".asset"));
  }
  std::string assetId(const std::string &name) const {
    return assets.assetByPath(path(name)).id;
  }

  void edit(const std::function<void(PhSceneFlow &)> &work) {
    scenes.findRuntimeForSceneId(flowId)->runTaskSync(
        [&](PhScene &scene) { work(dynamic_cast<PhSceneFlow &>(scene)); });
  }
  template <typename T> static T *first(PhSceneFlow &flow) {
    for (PhGraphNode *node : flow.graph().nodes())
      if (auto *found = dynamic_cast<T *>(node))
        return found;
    return nullptr;
  }
  static PhSceneStateNode *addState(PhSceneFlow &flow, const std::string &name,
                                    std::vector<std::string> ids) {
    auto *state = dynamic_cast<PhSceneStateNode *>(
        flow.graph().createNode("SceneStateNode"));
    state->setName(name);
    state->setScenes(ids);
    return state;
  }
  static PhSceneTransitionNode *
  addWay(PhSceneFlow &flow, PhSceneStateNode *from, PhSceneStateNode *to) {
    auto *way = dynamic_cast<PhSceneTransitionNode *>(
        flow.graph().createNode("SceneTransitionNode"));
    if (from)
      EXPECT_TRUE(flow.graph().connectByPortNames(from, "onward", way, "from"));
    EXPECT_TRUE(flow.graph().connectByPortNames(way, "to", to, "enter"));
    return way;
  }

  // "One" is on first, "Two" is beside it; what there is between them is the
  // test's.
  struct Two {
    PhSceneStateNode *one;
    PhSceneStateNode *two;
  };
  Two twoStates(PhSceneFlow &flow) const {
    auto *one = first<PhSceneStateNode>(flow);
    one->setName("One");
    one->setScenes({assetId("One")});
    return {one, addState(flow, "Two", {assetId("Two")})};
  }

  void play() { scenes.startScene(flowId); }
  bool until(const std::function<bool()> &isSo,
             std::chrono::milliseconds wait = 20s) {
    const auto end = std::chrono::steady_clock::now() + wait;
    while (!isSo()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      engine.update();
      std::this_thread::sleep_for(1ms);
    }
    return true;
  }
  void pass(std::chrono::milliseconds time) {
    until([] { return false; }, time);
  }
  bool isOn(const std::string &state) const {
    const auto info = director.find(flowId);
    return info && info->state == state;
  }
  std::optional<State> stateOf(const std::string &name) const {
    return scenes.findSceneStateForId(scenes.getSceneId(path(name)));
  }
  PhDiagnostic statusOf(const std::string &node) {
    PhDiagnostic status;
    edit([&](PhSceneFlow &flow) {
      for (PhGraphNode *each : flow.graph().nodes())
        if (each->name() == node)
          status = dynamic_cast<PhSceneFlowPart &>(*each).status();
    });
    return status;
  }

  PhEngine &engine = PhEngine::instance();
  PhAssetServer &assets = engine.getSubsystem<PhAssetServer>();
  PhSceneServer &scenes = engine.getSubsystem<PhSceneServer>();
  PhSceneDirector &director = engine.getSubsystem<PhSceneDirector>();
  std::string flowId;
  fs::path root;
  fs::path oldAssetsRoot;
};

// A device that counts how often it is opened and closed.
struct Device {
  int opened = 0;
  int closed = 0;
};
class CountedTarget : public PhOutputTarget {
public:
  explicit CountedTarget(Device &device) : _device(device) {}
  bool open() override { return ++_device.opened > 0; }
  void close() override { ++_device.closed; }
  void present(PhOutputCompositor &,
               const std::vector<PhOutputFeed> &) override {}
  PhOutputTargetCaps caps() const override {
    PhOutputTargetCaps caps;
    caps.requiresMainThread = true;
    return caps;
  }
  std::string describe() const override { return "Counted"; }

private:
  Device &_device;
};
class CountedOutputResource : public PhOutputResource {
public:
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &) override {
    return std::make_unique<CountedTarget>(device);
  }
  PhVector2i defaultResolution() const override { return {64, 64}; }
  Device device;
};

} // namespace

// Both go out through one device: it shows the one that is on, and is never
// without a picture in between.
TEST_F(PhSceneFlowTest, AnOutputGoesOverFromStateToState) {
  auto &outputs = engine.getSubsystem<PhOutputServer>();
  auto &resources = engine.getSubsystem<PhResourceServer>();
  auto wall = resources.create<CountedOutputResource>("devices/Wall");
  std::vector<std::string> ids;
  for (const char *name : {"Left", "Right"}) {
    ASSERT_TRUE(assets.createAsset("SceneComposite", path(name)));
    const std::string id = scenes.openSceneAsset(path(name));
    scenes.holdScene(id, "editor");
    scenes.findRuntimeForSceneId(id)->runTaskSync([&](PhScene &scene) {
      auto *canvas =
          dynamic_cast<PhSceneComposite &>(scene).rootLayer()->addChild(
              std::make_unique<PhLayer>("Canvas"));
      canvas->setSize({64.0f, 64.0f});
      canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
      auto output = std::make_shared<PhOutputLayerComponent>();
      output->setTarget(wall);
      output->setOutputEnabled(true);
      canvas->addComponent(std::move(output));
    });
    ids.push_back(id);
  }
  const auto sent = [&] {
    std::vector<std::string> from;
    for (const auto &output : outputs.outputs())
      from.push_back(output.sceneId);
    return from;
  };
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    one->setScenes({assetId("Left")});
    two->setScenes({assetId("Right")});
  });
  play();
  ASSERT_TRUE(
      until([&] { return isOn("One") && sent() == std::vector{ids[0]}; }));
  const Device before = wall->device;
  director.goTo("Two", flowId);
  ASSERT_TRUE(
      until([&] { return isOn("Two") && sent() == std::vector{ids[1]}; }));
  EXPECT_EQ(wall->device.opened, before.opened);
  EXPECT_EQ(wall->device.closed, before.closed);
  outputs.clear();
  for (const std::string &id : ids)
    scenes.releaseScene(id, "editor", true);
  resources.destroy("devices/Wall");
}

TEST_F(PhSceneFlowTest, ItBeginsWithTheStateItsStartLeadsTo) {
  edit([&](PhSceneFlow &flow) { twoStates(flow); });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_EQ(stateOf("One"), State::Running);
  EXPECT_EQ(stateOf("Two"), std::nullopt) << "nobody needs it yet";
  edit([](PhSceneFlow &flow) {
    EXPECT_EQ(flow.currentState(), "One");
    EXPECT_TRUE(first<PhSceneStateNode>(flow)->isActive());
  });
}

TEST_F(PhSceneFlowTest, TheNextPlaysBeforeTheLastStops) {
  edit([&](PhSceneFlow &flow) { twoStates(flow); });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  const std::string one = scenes.getSceneId(path("One"));

  ASSERT_TRUE(director.goTo("Two", ""));
  ASSERT_TRUE(until([&] {
    if (!isOn("Two"))
      EXPECT_EQ(stateOf("One"), State::Running);
    return isOn("Two");
  }));
  const std::string two = scenes.getSceneId(path("Two"));
  EXPECT_GT(PhSceneBoard::stepCount(two), 0u);
  EXPECT_TRUE(until([&] { return stateOf("One") == State::Stopped; }));
  EXPECT_TRUE(director.isOffAir(one));
  EXPECT_FALSE(director.isOffAir(two));

  ASSERT_TRUE(director.goTo("One", flowId));
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_EQ(scenes.getSceneId(path("One")), one) << "it was kept open";
  EXPECT_FALSE(director.isOffAir(one));
  EXPECT_FALSE(director.goTo("Nowhere", flowId));
}

TEST_F(PhSceneFlowTest, AWayIsOpenOnlyFromItsState) {
  std::string back;
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    addWay(flow, one, two)->setWhen(PhSceneTransitionWhen::After);
    first<PhSceneTransitionNode>(flow)->setSeconds(0.3);
    back = addWay(flow, two, one)->id();
  });
  const auto press = [&] {
    edit([&](PhSceneFlow &flow) {
      flow.graph().findNodeRecursive(back)->process();
    });
  };
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  press();
  ASSERT_TRUE(until([&] { return isOn("Two"); })) << "by itself, after a while";
  const auto info = director.find(flowId);
  ASSERT_TRUE(info);
  EXPECT_EQ(info->entered, 2u);
  pass(500ms);
  EXPECT_TRUE(isOn("Two")) << "the press before it was on is not kept";
  press();
  EXPECT_TRUE(until([&] { return isOn("One"); }));
}

TEST_F(PhSceneFlowTest, AStateMadeReadyWaitsToBeTaken) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    addState(flow, "Three", {assetId("Three")});
    auto *way = addWay(flow, one, two);
    way->setWhen(PhSceneTransitionWhen::After);
    way->setSeconds(1000.0);
    way->setTransition(PhTransition::Crossfade);
    way->setDuration(0.2);
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_FALSE(director.take("")) << "there is none";

  const auto isReady = [&] {
    return director.find(flowId)->phase == PhSceneFlowPhase::Ready;
  };
  EXPECT_FALSE(director.prepare("Nowhere", ""));
  ASSERT_TRUE(director.prepare("Two", ""));
  ASSERT_TRUE(until(isReady));
  pass(200ms);
  EXPECT_TRUE(isOn("One"));
  EXPECT_TRUE(director.find(flowId)->isHeld);
  EXPECT_FALSE(director.isBusy());
  EXPECT_FALSE(director.isPreparing());
  EXPECT_EQ(stateOf("Two"), State::Stopped) << "open, and not begun";
  EXPECT_TRUE(director.isOffAir(scenes.getSceneId(path("Two"))));
  // What the nodes say is looked at a few times a second, not in every step.
  const auto saysSo = [&] {
    return statusOf("Two").message == "Ready to be taken.";
  };
  EXPECT_TRUE(until(saysSo)) << statusOf("Two").message;

  ASSERT_TRUE(director.take(""));
  ASSERT_TRUE(until([&] { return isOn("Two"); }));
  EXPECT_EQ(director.find(flowId)->nextId, "");

  // Let go of, it is closed again; asked for like any other, it just comes.
  ASSERT_TRUE(director.prepare("Three", flowId));
  ASSERT_TRUE(until(isReady));
  ASSERT_TRUE(director.letGo(flowId));
  EXPECT_TRUE(until([&] { return !stateOf("Three"); }));
  EXPECT_TRUE(isOn("Two"));
  EXPECT_FALSE(director.find(flowId)->isHeld);
  ASSERT_TRUE(director.prepare("Three", flowId));
  ASSERT_TRUE(director.take(flowId)) << "at once";
  EXPECT_TRUE(until([&] { return isOn("Three"); }));
  ASSERT_TRUE(director.prepare("Two", flowId));
  ASSERT_TRUE(until(isReady));
  ASSERT_TRUE(director.goTo("One", flowId));
  EXPECT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_FALSE(director.find(flowId)->isHeld) << "another came";
}

TEST_F(PhSceneFlowTest, ItIsMadeReadyAndTakenFromTheGraph) {
  std::string press, take;
  const auto pulse = [&](const std::string &id) {
    edit([&](PhSceneFlow &flow) {
      flow.graph().findNodeRecursive(id)->trigger("to");
    });
  };
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    auto *three = addState(flow, "Three", {assetId("Three")});
    // ⚠️ Time goes on while one is ready: a way that is due is taken.
    auto *way = addWay(flow, two, three);
    way->setWhen(PhSceneTransitionWhen::After);
    way->setSeconds(1.0);
    // Two that stand for whatever a graph hears.
    auto *ready = flow.graph().createNode("SceneTransitionNode");
    auto *taken = flow.graph().createNode("SceneTransitionNode");
    auto *taker = flow.graph().createNode("SceneTakeNode");
    flow.graph().connectByPortNames(ready, "to", two, "prepare");
    flow.graph().connectByPortNames(taken, "to", taker, "take");
    press = ready->id();
    take = taken->id();
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  pulse(press);
  ASSERT_TRUE(until(
      [&] { return director.find(flowId)->phase == PhSceneFlowPhase::Ready; }));
  EXPECT_TRUE(isOn("One"));
  pulse(take);
  ASSERT_TRUE(until([&] { return isOn("Two"); }));
  director.prepare("One", flowId);
  EXPECT_TRUE(until([&] { return isOn("Three"); }));
}

TEST_F(PhSceneFlowTest, OneThatDoesNotGetReadyIsNoReasonToGoAnywhere) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    two->setScenes({"gone"});
    auto *refuge = addState(flow, "Refuge", {assetId("Three")});
    flow.graph().connectByPortNames(first<PhSceneFlowStartNode>(flow), "failed",
                                    refuge, "enter");
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  ASSERT_TRUE(director.prepare("Two", flowId));
  ASSERT_TRUE(until([&] { return !director.find(flowId)->problem.empty(); }));
  pass(300ms);
  EXPECT_TRUE(isOn("One"));
  director.goTo("Two", flowId);
  EXPECT_TRUE(until([&] { return isOn("Refuge"); }));
}

TEST_F(PhSceneFlowTest, AStateIsOverWithTheTimelineOfItsFirstScene) {
  const std::string one = scenes.openSceneAsset(path("One"));
  scenes.findRuntimeForSceneId(one)->runTaskSync([](PhScene &scene) {
    auto *timeline = static_cast<PhTimelineComponent3d *>(
        dynamic_cast<PhScene3d &>(scene).createNode("Show")->createComponent(
            "TimelineComponent3d"));
    PhTimeline content;
    content.setDuration(0.5);
    timeline->setTimeline(content);
    timeline->setLoop(false);
    timeline->setAutoPlay(true);
  });
  edit([&](PhSceneFlow &flow) {
    const auto [first, second] = twoStates(flow);
    addWay(flow, first, second)->setWhen(PhSceneTransitionWhen::Finished);
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_TRUE(until([&] { return isOn("Two"); }));
}

TEST_F(PhSceneFlowTest, ASceneOfBothStatesJustGoesOn) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    one->setScenes({assetId("One"), assetId("Three")});
    two->setScenes({assetId("Two"), assetId("Three")});
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  int stops = 0;
  const auto heard = scenes.stateChanged().connect(
      [&, three = scenes.getSceneId(path("Three"))](const auto &event) {
        stops += event.sceneId == three && event.state != State::Running;
      });
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return isOn("Two"); }));
  ASSERT_TRUE(until([&] { return stateOf("One") == State::Stopped; }));
  scenes.stateChanged().disconnect(heard);
  EXPECT_EQ(stops, 0);
  EXPECT_EQ(stateOf("Three"), State::Running);
}

TEST_F(PhSceneFlowTest, WhatIsAlwaysOnPlaysWithEveryState) {
  edit([&](PhSceneFlow &flow) {
    twoStates(flow);
    dynamic_cast<PhAlwaysOnNode *>(flow.graph().createNode("AlwaysOnNode"))
        ->setScenes({assetId("Three")});
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_EQ(stateOf("Three"), State::Running);
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return isOn("Two"); }));
  pass(100ms);
  EXPECT_EQ(stateOf("Three"), State::Running);
  EXPECT_FALSE(director.isOffAir(scenes.getSceneId(path("Three"))));
}

TEST_F(PhSceneFlowTest, WhatBecomesOfThemIsTheStates) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    one->setOnLeave(PhSceneLeave::Pause);
    two->setOnLeave(PhSceneLeave::Close);
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return stateOf("One") == State::Paused; }));
  director.goTo("One", flowId);
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_EQ(stateOf("One"), State::Running);
  EXPECT_TRUE(until([&] { return stateOf("Two") == std::nullopt; }));
}

// The editor has it in a tab: it is played and stopped, and stays.
TEST_F(PhSceneFlowTest, ASceneSomebodyElseHasIsNotClosed) {
  const std::string two = scenes.openSceneAsset(path("Two"));
  scenes.holdScene(two, "editor");
  edit([&](PhSceneFlow &flow) {
    twoStates(flow).two->setOnLeave(PhSceneLeave::Close);
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return isOn("Two"); }));
  // Nor does the flow lose one whose tab is closed.
  EXPECT_FALSE(scenes.releaseScene(two, "editor", true));
  EXPECT_EQ(stateOf("Two"), State::Running);
  scenes.holdScene(two, "editor");

  director.goTo("One", flowId);
  ASSERT_TRUE(until([&] { return stateOf("Two") == State::Stopped; }));
  pass(100ms);
  EXPECT_TRUE(scenes.hasSceneId(two));
  EXPECT_TRUE(scenes.releaseScene(two, "editor", true));
}

TEST_F(PhSceneFlowTest, AStateThatDoesNotComeLeavesTheShowAsItIs) {
  edit([&](PhSceneFlow &flow) {
    twoStates(flow).two->setScenes({"not-an-asset"});
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return !director.find(flowId)->problem.empty(); }));
  pass(100ms);
  EXPECT_TRUE(isOn("One"));
  EXPECT_EQ(stateOf("One"), State::Running);
  edit([](PhSceneFlow &flow) {
    EXPECT_EQ(flow.status().severity, PhSeverity::Error);
  });
}

TEST_F(PhSceneFlowTest, ItTakesRefugeWhereStartSaysSo) {
  edit([&](PhSceneFlow &flow) {
    twoStates(flow).two->setScenes({"not-an-asset"});
    auto *refuge = addState(flow, "Refuge", {assetId("Three")});
    EXPECT_TRUE(flow.graph().connectByPortNames(
        first<PhSceneFlowStartNode>(flow), "failed", refuge, "enter"));
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Two", flowId);
  EXPECT_TRUE(until([&] { return isOn("Refuge"); }));
}

// It would be tried again in every step.
TEST_F(PhSceneFlowTest, ARefugeThatFailsIsNotTriedForEver) {
  edit([&](PhSceneFlow &flow) {
    twoStates(flow).two->setScenes({"not-an-asset"});
    auto *refuge = addState(flow, "Refuge", {"nor-this"});
    EXPECT_TRUE(flow.graph().connectByPortNames(
        first<PhSceneFlowStartNode>(flow), "failed", refuge, "enter"));
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  const auto failures = [&] {
    const auto events = director.eventsSince(flowId, 0);
    return std::ranges::count(events, PhSceneFlowEventKind::Failed,
                              &PhSceneFlowEvent::kind);
  };
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return failures() == 2; }));
  pass(300ms);
  EXPECT_EQ(failures(), 2);
  EXPECT_TRUE(isOn("One"));
}

TEST_F(PhSceneFlowTest, StoppingItStopsTheShow) {
  const std::string three = scenes.openSceneAsset(path("Three"));
  scenes.startScene(three);
  edit([&](PhSceneFlow &flow) {
    twoStates(flow).one->setScenes({assetId("One"), assetId("Three")});
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  scenes.stopScene(flowId);
  EXPECT_TRUE(until([&] { return stateOf("One") == std::nullopt; }))
      << "it opened it";
  EXPECT_EQ(stateOf("Three"), State::Running) << "it played before";
  EXPECT_FALSE(director.find(flowId));
  EXPECT_FALSE(director.isOffAir(three));
}

TEST_F(PhSceneFlowTest, ItSaysWhatIsWrongWithIt) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    addWay(flow, one, two)->setName("Unfired");
    auto *loose = flow.graph().createNode("SceneTransitionNode");
    loose->setName("Loose");
    addState(flow, "Alone", {assetId("Three")});
    auto *wrong = addState(flow, "Wrong", {assetId("Flow")});
    addWay(flow, two, wrong)->setWhen(PhSceneTransitionWhen::After);
  });
  // Without anyone asking: as it is edited, and as the scenes are found.
  pass(100ms);
  EXPECT_EQ(statusOf("One").severity, PhSeverity::Info);
  EXPECT_EQ(statusOf("Two").severity, PhSeverity::Warning);
  EXPECT_EQ(statusOf("Unfired").severity, PhSeverity::Warning);
  EXPECT_EQ(statusOf("Loose").severity, PhSeverity::Warning);
  EXPECT_EQ(statusOf("Alone").message, "Nothing leads to it.");
  EXPECT_EQ(statusOf("Wrong").severity, PhSeverity::Error);
  edit([](PhSceneFlow &flow) {
    EXPECT_EQ(flow.status().severity, PhSeverity::Error) << "the worst of it";
  });
}

// What stays on the disk of a flow with One and Two.
class PhSceneFlowKeptTest : public PhSceneFlowTest {
protected:
  void SetUp() override {
    PhSceneFlowTest::SetUp();
    PhFilePath::setLocalRoot(root / "local");
    director.setResumes(true);
    edit([&](PhSceneFlow &flow) {
      const auto states = twoStates(flow);
      one = states.one->id();
      two = states.two->id();
    });
    // Its asset is known to be the open scene's.
    pass(20ms);
  }
  void TearDown() override {
    PhSceneFlowTest::TearDown();
    director.setResumes(false);
    PhFilePath::setLocalRoot({});
  }
  // As a run before this one left it.
  void leave(const std::string &state, int resumed, bool isEnded) {
    PhSceneFlowJournal().keep(assetId("Flow"), {state, resumed, isEnded});
  }
  PhSceneFlowJournal::Kept kept() {
    pass(50ms);
    return PhSceneFlowJournal()
        .kept(assetId("Flow"))
        .value_or(PhSceneFlowJournal::Kept{});
  }
  std::string beginsWith(PhSceneResume resume) {
    edit([&](PhSceneFlow &flow) {
      first<PhSceneFlowStartNode>(flow)->setResume(resume);
    });
    play();
    EXPECT_TRUE(until([&] { return isOn("One") || isOn("Two"); }));
    EXPECT_EQ(director.find(flowId)->entered, 1u);
    return director.find(flowId)->state;
  }
  std::string one, two;
};

TEST_F(PhSceneFlowKeptTest, AfterAFailureItGoesOnWhereItWas) {
  leave(two, 0, false);
  EXPECT_EQ(beginsWith(PhSceneResume::AfterFailure), "Two");
  EXPECT_EQ(kept().resumed, 1) << "it has not lasted yet";
  director.goTo("One", flowId);
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_EQ(kept().stateId, one);
  EXPECT_EQ(kept().resumed, 0);
  EXPECT_FALSE(kept().isEnded);
  scenes.stopScene(flowId);
  EXPECT_TRUE(until([&] { return kept().isEnded; }));
  // Started again in the same run, somebody wants it from its beginning.
  director.goTo("Two", flowId);
  play();
  EXPECT_TRUE(until([&] { return isOn("One"); }));
}

TEST_F(PhSceneFlowKeptTest, AfterAStopOnlyIfItAlwaysDoes) {
  leave(two, 0, true);
  EXPECT_EQ(beginsWith(PhSceneResume::AfterFailure), "One");
}
TEST_F(PhSceneFlowKeptTest, AlwaysIsAfterAStopToo) {
  leave(two, 1, true);
  EXPECT_EQ(beginsWith(PhSceneResume::Always), "Two");
}
TEST_F(PhSceneFlowKeptTest, NotTwiceWithOneThatDoesNotLast) {
  leave(two, 2, false);
  EXPECT_EQ(beginsWith(PhSceneResume::Always), "One");
}
TEST_F(PhSceneFlowKeptTest, NeverUnlessItSaysSo) {
  leave(two, 0, false);
  EXPECT_EQ(beginsWith(PhSceneResume::Never), "One");
  EXPECT_EQ(kept().stateId, two) << "nor is it kept";
}
TEST_F(PhSceneFlowKeptTest, NotWhileSomebodyWorksOnIt) {
  leave(two, 0, false);
  director.setResumes(false);
  EXPECT_EQ(beginsWith(PhSceneResume::Always), "One");
  EXPECT_EQ(kept().stateId, two);
}
TEST_F(PhSceneFlowKeptTest, OneThatIsGoneIsNoReasonToHaveNothingOn) {
  leave(two, 0, false);
  edit([&](PhSceneFlow &flow) {
    dynamic_cast<PhSceneStateNode *>(flow.graph().findNodeRecursive(two))
        ->setScenes({"gone"});
  });
  EXPECT_EQ(beginsWith(PhSceneResume::AfterFailure), "One");
}

TEST_F(PhSceneFlowKeptTest, WhatHappensIsWrittenDown) {
  edit([&](PhSceneFlow &flow) {
    first<PhSceneFlowStartNode>(flow)->setLog(true);
    flow.graph().findNodeRecursive(two)->setName("=Two, \"late\"");
    addState(flow, "Gone", {"gone"});
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  pass(300ms);
  director.goTo(two, flowId);
  ASSERT_TRUE(until([&] { return director.find(flowId)->stateId == two; }));
  director.goTo("Gone", flowId);
  ASSERT_TRUE(until([&] { return !director.find(flowId)->problem.empty(); }));
  const auto tallies = director.tallies(flowId);
  ASSERT_EQ(tallies.size(), 3u);
  EXPECT_EQ(tallies[0].state, "One");
  EXPECT_EQ(tallies[0].visits, 1u);
  EXPECT_GE(tallies[0].seconds, 0.3);
  EXPECT_EQ(tallies[1].visits, 1u);
  EXPECT_GT(tallies[1].seconds, 0.0) << "it is still on";
  EXPECT_EQ(tallies[2].visits, 0u);
  scenes.stopScene(flowId);

  std::string text;
  ASSERT_TRUE(until([&] {
    text.clear();
    std::error_code ignored;
    for (const auto &file : fs::directory_iterator(
             root / "local" / "scene-flows" / "Show", ignored)) {
      EXPECT_TRUE(
          PhFilePath::toUtf8(file.path().filename()).starts_with("Flow "));
      std::ifstream in(file.path(), std::ios::binary);
      text.assign(std::istreambuf_iterator<char>(in), {});
    }
    return text.find(",stopped,") != std::string::npos;
  }));
  EXPECT_TRUE(text.starts_with("\xEF\xBB\xBFtime,event,state,before,"));
  EXPECT_NE(text.find(",started,,,,"), std::string::npos) << text;
  EXPECT_NE(text.find(",entered,One,,,"), std::string::npos) << text;
  EXPECT_NE(text.find(",entered,\"'=Two, \"\"late\"\"\",One,0."),
            std::string::npos)
      << text;
  EXPECT_NE(text.find(",failed,Gone,,,"), std::string::npos) << text;
}

// The application is closed while it plays.
TEST_F(PhSceneFlowKeptTest, ClosingTheProjectIsAStopToo) {
  edit([&](PhSceneFlow &flow) {
    first<PhSceneFlowStartNode>(flow)->setLog(true);
  });
  EXPECT_EQ(beginsWith(PhSceneResume::AfterFailure), "One");
  const fs::path folder = PhSceneFlowJournal::folder();
  engine.closeProject();
  std::string table, kept;
  ASSERT_TRUE(until([&] {
    std::error_code ignored;
    for (const auto &file : fs::directory_iterator(folder, ignored)) {
      std::ifstream in(file.path(), std::ios::binary);
      (file.path().extension() == ".csv" ? table : kept)
          .assign(std::istreambuf_iterator<char>(in), {});
    }
    return table.find(",stopped,,One,") != std::string::npos &&
           kept.find("\"ended\": true") != std::string::npos;
  })) << table
      << kept;
}

TEST_F(PhSceneFlowTest, AControlPanelWorksIt) {
  using Ask = PhPanelFlows::Ask;
  PhPanelFlows &flows = phScenePanelFlows();
  edit([&](PhSceneFlow &flow) { twoStates(flow); });
  pass(20ms);
  EXPECT_FALSE(flows.now("")) << "it does not play";
  EXPECT_FALSE(flows.ask("", Ask::GoTo, "Two"));
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  const auto now = flows.now(assetId("Flow"));
  ASSERT_TRUE(now);
  ASSERT_EQ(now->states.size(), 2u);
  EXPECT_EQ(now->states[1].second, "Two");
  EXPECT_EQ(now->on, now->states[0].first);
  EXPECT_FALSE(flows.now("another"));
  ASSERT_TRUE(flows.ask("", Ask::Prepare, now->states[1].first));
  ASSERT_TRUE(until([&] { return flows.now("")->isReady; }));
  EXPECT_TRUE(flows.now("")->isHeld);
  ASSERT_TRUE(flows.ask("", Ask::Take, ""));
  EXPECT_TRUE(until([&] { return isOn("Two"); }));
  EXPECT_FALSE(flows.ask("", Ask::GoTo, "Nowhere"));
}

// A state of a flow that is a flow: "Part", which goes from A to B by itself.
class PhSceneFlowWithinTest : public PhSceneFlowTest {
protected:
  void SetUp() override {
    PhSceneFlowTest::SetUp();
    if (HasFatalFailure())
      return;
    ASSERT_TRUE(assets.createAsset("SceneFlow", path("Part")));
    partId = scenes.openSceneAsset(path("Part"));
    part([&](PhSceneFlow &flow) {
      auto *a = first<PhSceneStateNode>(flow);
      a->setName("A");
      a->setScenes({assetId("Two")});
      auto *b = addState(flow, "B", {assetId("Three")});
      auto *way = addWay(flow, a, b);
      way->setWhen(PhSceneTransitionWhen::After);
      way->setSeconds(0.5);
    });
    edit([&](PhSceneFlow &flow) {
      auto *one = first<PhSceneStateNode>(flow);
      one->setName("One");
      one->setScenes({assetId("One")});
      addState(flow, "Inner", {assetId("Part")});
    });
  }
  void part(const std::function<void(PhSceneFlow &)> &work) {
    scenes.findRuntimeForSceneId(partId)->runTaskSync(
        [&](PhScene &scene) { work(dynamic_cast<PhSceneFlow &>(scene)); });
  }
  std::string inPart() const {
    const auto info = director.find(partId);
    return info ? info->state : std::string("does not play");
  }
  std::string partId;
};

TEST_F(PhSceneFlowWithinTest, ItBeginsAndEndsWithItsState) {
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_FALSE(director.find(partId));
  ASSERT_TRUE(director.goTo("Inner", ""));
  ASSERT_TRUE(until([&] {
    const std::string two = scenes.getSceneId(path("Two"));
    if (!isOn("Inner") && !two.empty() && director.find(partId))
      EXPECT_TRUE(inPart().empty() || director.isOffAir(two))
          << "the state it is for is not on";
    return isOn("Inner");
  }));
  EXPECT_EQ(inPart(), "A") << "it came with a state on";
  EXPECT_EQ(director.find(partId)->within, flowId);
  EXPECT_EQ(director.find(flowId)->within, "");
  EXPECT_EQ(stateOf("Two"), State::Running);
  EXPECT_FALSE(director.isOffAir(scenes.getSceneId(path("Two"))));
  EXPECT_TRUE(until([&] { return inPart() == "B"; })) << "by itself";
  EXPECT_TRUE(isOn("Inner"));
  // Either is found by its name, the one around first.
  EXPECT_TRUE(director.goTo("A", ""));
  EXPECT_TRUE(until([&] { return inPart() == "A"; }));
  EXPECT_TRUE(director.goTo("One", ""));
  EXPECT_TRUE(until([&] {
    return isOn("One") && !director.find(partId) &&
           stateOf("Two") != State::Running &&
           stateOf("Three") != State::Running;
  }));
  // And from its beginning again.
  EXPECT_TRUE(director.goTo("Inner", ""));
  EXPECT_TRUE(until([&] { return isOn("Inner"); }));
  EXPECT_EQ(inPart(), "A");
  // The one around goes, and all with it.
  scenes.stopScene(flowId);
  EXPECT_TRUE(until([&] {
    return director.flows().empty() && stateOf("Two") != State::Running;
  }));
}

TEST_F(PhSceneFlowWithinTest, AStateOffersTheOtherFlows) {
  pass(20ms);
  edit([&](PhSceneFlow &flow) {
    flow.previewExpressions();
    const auto *state = first<PhSceneStateNode>(flow);
    const std::string offered = state->sceneOptions();
    EXPECT_NE(offered.find(assetId("Part")), std::string::npos) << offered;
    EXPECT_EQ(offered.find(assetId("Flow")), std::string::npos) << offered;
  });
  EXPECT_NE(director.pictureOptions({assetId("Part")}).find("\tPart"),
            std::string::npos);
}

TEST_F(PhSceneFlowWithinTest, ItsStateIsOverWithIt) {
  part([](PhSceneFlow &flow) {
    first<PhSceneTransitionNode>(flow)->setSeconds(0.1);
  });
  const std::string three = scenes.openSceneAsset(path("Three"));
  scenes.findRuntimeForSceneId(three)->runTaskSync([](PhScene &scene) {
    auto *timeline = static_cast<PhTimelineComponent3d *>(
        dynamic_cast<PhScene3d &>(scene).createNode("Show")->createComponent(
            "TimelineComponent3d"));
    PhTimeline content;
    content.setDuration(0.3);
    timeline->setTimeline(content);
    timeline->setLoop(false);
    timeline->setAutoPlay(true);
  });
  edit([&](PhSceneFlow &flow) {
    PhSceneStateNode *one = nullptr, *inner = nullptr;
    for (PhGraphNode *node : flow.graph().nodes())
      if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
        (state->name() == "One" ? one : inner) = state;
    addWay(flow, inner, one)->setWhen(PhSceneTransitionWhen::Finished);
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Inner", flowId);
  ASSERT_TRUE(until([&] { return isOn("Inner"); }));
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_EQ(director.find(flowId)->entered, 3u);
}

// Neither directly nor through another.
TEST_F(PhSceneFlowWithinTest, ItCannotHaveTheOneItIsIn) {
  part([&](PhSceneFlow &flow) {
    first<PhSceneStateNode>(flow)->setScenes({assetId("Flow")});
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Inner", flowId);
  ASSERT_TRUE(until([&] { return !director.find(flowId)->problem.empty(); }));
  const std::string why = director.find(flowId)->problem;
  EXPECT_NE(why.find("in itself"), std::string::npos) << why;
  EXPECT_TRUE(isOn("One"));
  EXPECT_TRUE(until([&] { return !director.find(partId); }));
}

// Three states, each with a canvas of its own, and somebody who shows the flow
// without drawing anything.
class PhSceneFlowChangeTest : public PhSceneFlowTest {
protected:
  void SetUp() override {
    PhSceneFlowTest::SetUp();
    if (HasFatalFailure())
      return;
    for (const char *name : {"Left", "Right", "Middle"}) {
      ASSERT_TRUE(assets.createAsset("SceneComposite", path(name)));
      const std::string id = scenes.openSceneAsset(path(name));
      scenes.holdScene(id, "editor");
      ids.push_back(id);
      scenes.findRuntimeForSceneId(id)->runTaskSync([&](PhScene &scene) {
        for (const char *canvas : {"Main", "Other"}) {
          auto *node =
              dynamic_cast<PhSceneComposite &>(scene).rootLayer()->addChild(
                  std::make_unique<PhLayer>(canvas));
          node->setSize({16.0f, 16.0f});
          node->addComponent(std::make_shared<PhCanvasLayerComponent>());
          canvases.push_back(node->id());
        }
      });
    }
    edit([&](PhSceneFlow &flow) {
      const auto [one, two] = twoStates(flow);
      one->setScenes({assetId("Left")});
      two->setScenes({assetId("Right")});
      two->setPicture(canvases[3]);
      addState(flow, "Three", {assetId("Middle")});
      auto *way = addWay(flow, one, two);
      way->setTransition(PhTransition::Wipe);
      way->setDuration(0.5);
      wayId = way->id();
    });
  }
  void TearDown() override {
    viewer.reset();
    for (const std::string &id : ids)
      scenes.releaseScene(id, "editor", true);
    PhSceneFlowTest::TearDown();
  }

  PhProgram look(bool hasAll = true) {
    const PhProgram program = viewer->look("").value_or(PhProgram{});
    viewer->setInHand(hasAll ? std::vector{program.on, program.next}
                             : std::vector{program.on});
    return program;
  }
  bool untilSeen(const std::function<bool(const PhProgram &)> &isSo,
                 bool hasAll = true) {
    return until([&] { return isSo(look(hasAll)); });
  }
  void playOne() {
    play();
    ASSERT_TRUE(untilSeen([&](const PhProgram &seen) {
      return isOn("One") && seen.on.canvasId == canvases[0];
    }));
  }
  PhSceneFlowPhase phase() const { return director.find(flowId)->phase; }
  PhAudioStem::Fade heard(const std::string &scene) const {
    return PhSceneBoard::playerOf(scene)->sound()->fade();
  }

  std::vector<std::string> ids, canvases;
  std::string wayId;
  std::unique_ptr<PhProgramViewer> viewer =
      std::make_unique<PhProgramViewer>("wall");
};

TEST_F(PhSceneFlowChangeTest, AStateOffersThePicturesOfItsScenes) {
  // Who opened them is heard of in the next update.
  pass(50ms);
  edit([&](PhSceneFlow &flow) {
    auto *one = first<PhSceneStateNode>(flow);
    const std::string offered = one->pictureOptions();
    EXPECT_NE(offered.find(canvases[0] + "\t"), std::string::npos) << offered;
    EXPECT_NE(offered.find(canvases[1] + "\t"), std::string::npos) << offered;
    EXPECT_EQ(offered.find(canvases[2]), std::string::npos) << offered;
  });
  EXPECT_NE(director.flowOptions().find(assetId("Flow")), std::string::npos);
}

TEST_F(PhSceneFlowChangeTest, TheLastPlaysUntilItIsOver) {
  playOne();
  const auto edges = PhSceneBoard::dependencies();
  EXPECT_TRUE(std::ranges::any_of(edges, [&](const PhSceneDependency &edge) {
    return edge.upstreamSceneId == ids[0] && edge.downstreamSceneId == "wall" &&
           edge.kind == PhSceneDependencyKind::Program;
  }));
  edit([&](PhSceneFlow &flow) {
    flow.graph().findNodeRecursive(wayId)->process();
  });
  ASSERT_TRUE(untilSeen([&](const PhProgram &seen) {
    return seen.on.canvasId == canvases[3];
  })) << "the picture the state names";
  EXPECT_TRUE(isOn("Two"));
  const PhProgram seen = look();
  EXPECT_EQ(seen.before.canvasId, canvases[0]);
  EXPECT_EQ(seen.change.look.kind, PhTransition::Wipe);
  EXPECT_DOUBLE_EQ(seen.change.duration, 0.5);
  EXPECT_EQ(phase(), PhSceneFlowPhase::Changing);
  EXPECT_EQ(stateOf("Left"), State::Running);
  // The sound with it.
  ASSERT_TRUE(until([&] { return heard(ids[0]).fadeOut == 0.5; }));
  EXPECT_DOUBLE_EQ(heard(ids[1]).fadeIn, 0.5);
  EXPECT_NEAR(heard(ids[0]).end - heard(ids[1]).begin, 0.5, 1e-6);

  ASSERT_TRUE(untilSeen([&](const PhProgram &now) {
    if (now.change.pictureSeconds() > 0.0 &&
        now.progress(PhShowClock::now()) < 1.0)
      EXPECT_EQ(stateOf("Left"), State::Running);
    return now.before.isEmpty();
  }));
  EXPECT_TRUE(untilSeen(
      [&](const PhProgram &) { return stateOf("Left") == State::Stopped; }));
  EXPECT_EQ(phase(), PhSceneFlowPhase::Settled);
}

// The way there is between the two; where there is none, at once.
TEST_F(PhSceneFlowChangeTest, WhoeverAsksForItGetsTheLookOfTheWay) {
  playOne();
  director.goTo("Two", flowId);
  ASSERT_TRUE(untilSeen([&](const PhProgram &) { return isOn("Two"); }));
  EXPECT_EQ(look().change.look.kind, PhTransition::Wipe);
  director.goTo("One", flowId);
  ASSERT_TRUE(untilSeen([&](const PhProgram &) { return isOn("One"); }));
  EXPECT_EQ(look().change.look.kind, PhTransition::Cut);
  EXPECT_EQ(phase(), PhSceneFlowPhase::Settled);
}

TEST_F(PhSceneFlowChangeTest, ItWaitsForThePictureOfWhoShowsIt) {
  playOne();
  director.goTo("Two", flowId);
  ASSERT_TRUE(untilSeen(
      [&](const PhProgram &seen) { return !seen.next.isEmpty(); }, false));
  const auto end = std::chrono::steady_clock::now() + 300ms;
  while (std::chrono::steady_clock::now() < end) {
    look(false);
    pass(5ms);
  }
  EXPECT_TRUE(isOn("One"));
  EXPECT_NE(stateOf("Right"), State::Running) << "it would be heard already";
  EXPECT_TRUE(untilSeen([&](const PhProgram &) { return isOn("Two"); }));
}

TEST_F(PhSceneFlowChangeTest, WhatIsAskedForMeanwhileComesAfter) {
  playOne();
  director.goTo("Two", flowId);
  ASSERT_TRUE(untilSeen([&](const PhProgram &) { return isOn("Two"); }));
  director.goTo("Three", flowId);
  bool wasAnnounced = false;
  ASSERT_TRUE(untilSeen([&](const PhProgram &seen) {
    if (phase() == PhSceneFlowPhase::Changing) {
      EXPECT_TRUE(isOn("Two"));
      wasAnnounced = wasAnnounced || director.find(flowId)->next == "Three";
    }
    return isOn("Three") && seen.on.canvasId == canvases[4];
  }));
  EXPECT_TRUE(wasAnnounced);
}

// With nobody to see it, only what is heard takes its time.
TEST_F(PhSceneFlowChangeTest, TheSoundMayTakeAnotherTime) {
  viewer.reset();
  edit([&](PhSceneFlow &flow) {
    auto *way = first<PhSceneTransitionNode>(flow);
    way->setTransition(PhTransition::Cut);
    way->setSoundFollows(false);
    way->setSoundDuration(0.3);
  });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return isOn("Two"); }));
  EXPECT_EQ(phase(), PhSceneFlowPhase::Changing);
  EXPECT_TRUE(until([&] { return heard(ids[1]).fadeIn == 0.3; }));
  EXPECT_EQ(stateOf("Left"), State::Running);
  EXPECT_TRUE(until([&] { return stateOf("Left") == State::Stopped; }));
  // Played by hand after that, it is heard.
  scenes.stopScene(flowId);
  ASSERT_TRUE(until([&] { return !director.find(flowId); }));
  scenes.startScene(ids[0]);
  ASSERT_TRUE(until([&] { return stateOf("Left") == State::Running; }));
  EXPECT_TRUE(until([&] { return heard(ids[0]) == PhAudioStem::Fade{}; }));
  scenes.stopScene(ids[0]);
}

// States in a group lead on as those beside it do.
TEST_F(PhSceneFlowTest, WhatComesNextIsReadFromTheWires) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    auto *delay = flow.graph().createNode("DelayNode");
    EXPECT_TRUE(flow.graph().connectByPortNames(one, "entered", delay, "in"));
    EXPECT_TRUE(flow.graph().connectByPortNames(delay, "out", two, "enter"));
    addWay(flow, two, one)->setWhen(PhSceneTransitionWhen::After);
    const PhSceneFlowPlan plan = flow.read();
    ASSERT_EQ(plan.states.size(), 2u);
    EXPECT_EQ(plan.states[0].next, std::vector{two->id()});
    EXPECT_EQ(plan.states[1].next, std::vector{one->id()});
    EXPECT_FALSE(flow.status().severity == PhSeverity::Warning);
  });
}

TEST_F(PhSceneFlowTest, ItIsSavedAndReadAsItIs) {
  edit([&](PhSceneFlow &flow) {
    const auto [one, two] = twoStates(flow);
    two->setOnLeave(PhSceneLeave::Close);
    two->setPicture("a-canvas");
    auto *way = addWay(flow, one, two);
    way->setTransition(PhTransition::Push);
    way->setDuration(2.5);
    way->setSoundFollows(false);
    way->setSoundDuration(4.0);
  });
  ASSERT_TRUE(scenes.saveSceneAsset(path("Flow")));
  ASSERT_TRUE(scenes.unregisterScene(path("Flow")));
  flowId = scenes.openSceneAsset(path("Flow"));
  ASSERT_FALSE(flowId.empty());
  edit([&](PhSceneFlow &flow) {
    EXPECT_EQ(flow.graph().nodeCount(), 4u) << "nothing of a new one beside it";
    EXPECT_EQ(flow.graph().connectionCount(), 3u);
    const PhSceneFlowPlan plan = flow.read();
    ASSERT_EQ(plan.states.size(), 2u);
    EXPECT_EQ(plan.states[0].scenes, std::vector{assetId("One")});
    EXPECT_EQ(plan.states[1].onLeave, PhSceneLeave::Close);
    EXPECT_EQ(plan.states[1].picture, "a-canvas");
    ASSERT_EQ(plan.ways.size(), 1u);
    EXPECT_EQ(plan.ways[0].change.look.kind, PhTransition::Push);
    EXPECT_DOUBLE_EQ(plan.ways[0].change.pictureSeconds(), 2.5);
    EXPECT_DOUBLE_EQ(plan.ways[0].change.soundSeconds(), 4.0);
  });
}

TEST_F(PhSceneFlowTest, OnlyAFlowOffersStates) {
  const auto offers = [](const PhGraph &graph, const std::string &type) {
    const auto names = graph.nodeTypeNames();
    return std::ranges::find(names, type) != names.end();
  };
  edit([&](PhSceneFlow &flow) {
    EXPECT_TRUE(offers(flow.graph(), "SceneStateNode"));
    EXPECT_TRUE(offers(flow.graph(), "DelayNode"));
  });
  PhGraphScene other;
  EXPECT_FALSE(offers(other.graph(), "SceneStateNode"));
}

// Saved stopped, as the editor leaves it.
TEST_F(PhSceneFlowTest, ItPlaysAtLaunch) {
  edit([&](PhSceneFlow &flow) { twoStates(flow); });
  ASSERT_TRUE(scenes.saveSceneAsset(path("Flow")));
  ASSERT_TRUE(scenes.unregisterScene(path("Flow")));
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  ASSERT_NE(launch, nullptr);
  launch->scenes = {"assets://Flow.asset"};
  EXPECT_EQ(scenes.runLaunchScenes(), 1u);
  launch->scenes.clear();
  flowId = scenes.getSceneId(path("Flow"));
  EXPECT_TRUE(until([&] { return isOn("One"); }));
}

// An editor makes a tab of each scene it hears of.
TEST_F(PhSceneFlowTest, AScenePlayedByItIsNoDocument) {
  edit([&](PhSceneFlow &flow) { twoStates(flow); });
  std::vector<bool> documents;
  const auto heard = scenes.opened().connect(
      [&](const auto &event) { documents.push_back(event.isDocument); });
  play();
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  scenes.opened().disconnect(heard);
  EXPECT_EQ(documents, std::vector{false});
}

// "Show" draws with a picture it is given, in two Scene Inputs; "Left" and
// "Right" have one each to give. Show plays in both states.
class PhSceneFlowWireTest : public PhSceneFlowTest {
protected:
  void SetUp() override {
    PhSceneFlowTest::SetUp();
    if (HasFatalFailure())
      return;
    for (const char *name : {"Left", "Right", "Show"}) {
      ASSERT_TRUE(assets.createAsset("SceneComposite", path(name)));
      const std::string id = scenes.openSceneAsset(path(name));
      inScene(name, [&](PhSceneComposite &scene) {
        auto *canvas =
            scene.rootLayer()->addChild(std::make_unique<PhLayer>("Main"));
        canvas->setSize({16.0f, 16.0f});
        canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
        canvases[name] = canvas->id();
        if (name == std::string("Show"))
          for (const char *opening : {"Back", "Front"}) {
            auto *layer = canvas->addChild(std::make_unique<PhLayer>(opening));
            auto input = std::make_shared<PhSceneInputLayerComponent>();
            inputs[opening] = input->id();
            layer->addComponent(std::move(input));
          }
      });
      ASSERT_TRUE(scenes.saveSceneAsset(path(name)));
      ASSERT_TRUE(scenes.unregisterScene(path(name)));
    }
    edit([&](PhSceneFlow &flow) {
      const auto [one, two] = twoStates(flow);
      one->setScenes({assetId("Show")});
      two->setScenes({assetId("Show")});
    });
  }

  void inScene(const std::string &name,
               const std::function<void(PhSceneComposite &)> &work) {
    scenes.findRuntimeForSceneId(scenes.getSceneId(path(name)))
        ->runTaskSync([&](PhScene &scene) {
          work(dynamic_cast<PhSceneComposite &>(scene));
        });
  }
  static PhSceneSetNode &setNamed(PhSceneFlow &flow, const std::string &name) {
    for (PhGraphNode *node : flow.graph().nodes())
      if (auto *set = dynamic_cast<PhSceneSetNode *>(node);
          set && set->name() == name)
        return *set;
    throw std::runtime_error("no " + name);
  }
  void put(const std::string &set, const std::string &scene) {
    edit([&](PhSceneFlow &flow) {
      auto node = std::make_shared<PhFlowSceneNode>();
      node->setName(scene);
      node->setSceneAsset(assetId(scene));
      flow.graph().addNodeToGroup(setNamed(flow, set).id(), std::move(node));
    });
  }
  static PhFlowSceneNode *nodeIn(PhSceneFlow &flow, const std::string &set,
                                 const std::string &scene) {
    for (PhGraphNode *node : setNamed(flow, set).container().nodes())
      if (node->name() == scene)
        return dynamic_cast<PhFlowSceneNode *>(node);
    return nullptr;
  }
  // Its pins, as "-in" and "+out", once they are `wanted`.
  bool untilPins(const std::string &set, const std::string &scene,
                 const std::vector<std::string> &wanted) {
    std::vector<std::string> names;
    const bool is = until(
        [&] {
          names.clear();
          edit([&](PhSceneFlow &flow) {
            for (PhGraphPort *port : nodeIn(flow, set, scene)->allPorts())
              names.push_back((port->isInput() ? "-" : "+") + port->name());
          });
          std::ranges::sort(names);
          return names == wanted;
        },
        10s);
    std::string all;
    for (const std::string &name : names)
      all += name + " ";
    EXPECT_TRUE(is) << all;
    return is;
  }
  void wire(const std::string &set, const std::string &from,
            const std::string &input,
            PhSceneWireSync sync = PhSceneWireSync::Auto) {
    ASSERT_TRUE(untilPins(set, from, {"+Main"}));
    ASSERT_TRUE(untilPins(set, "Show", {"+Main", "-Back", "-Front"}));
    edit([&](PhSceneFlow &flow) {
      PhFlowSceneNode *show = nodeIn(flow, set, "Show");
      EXPECT_TRUE(setNamed(flow, set).container().connect(
          nodeIn(flow, set, from)->findOutput("Main"), show->findInput(input)));
      show->setSync(input, sync);
    });
  }
  // The scene whose canvas an input is given, which it takes at once.
  std::string given(const std::string &input) {
    const std::string show = scenes.getSceneId(path("Show"));
    const auto picture = PhSceneWiring::look(show, inputs.at(input), {});
    if (!picture)
      return "";
    PhSceneWiring::look(show, inputs.at(input), *picture);
    for (const char *name : {"Left", "Right"})
      if (picture->canvasId == canvases.at(name))
        return picture->sceneId == scenes.getSceneId(path(name))
                   ? name
                   : std::string("not open");
    return "another";
  }
  std::optional<PhSceneDependency> edgeTo(const std::string &input) const {
    for (const PhSceneDependency &edge : PhSceneBoard::dependencies())
      if (edge.kind == PhSceneDependencyKind::Wire &&
          edge.viaId == inputs.at(input))
        return edge;
    return std::nullopt;
  }

  std::map<std::string, std::string> canvases, inputs;
};

// No scene of it is open: what they have is read from their files.
TEST_F(PhSceneFlowWireTest, ASceneNodeHasThePinsOfItsScene) {
  put("One", "Show");
  ASSERT_TRUE(untilPins("One", "Show", {"+Main", "-Back", "-Front"}));
  EXPECT_EQ(scenes.getSceneId(path("Show")), "") << "it was opened for that";

  // And open, as it is edited.
  scenes.openSceneAsset(path("Show"));
  inScene("Show", [&](PhSceneComposite &scene) {
    PhLayer *canvas = scene.rootLayer()->children().front();
    canvas->children().front()->setName("Behind");
    canvas->setName("Front"); // as an input is called, which is no matter
    canvas->addChild(std::make_unique<PhLayer>("Top"))
        ->addComponent(std::make_shared<PhSceneInputLayerComponent>());
  });
  EXPECT_TRUE(
      untilPins("One", "Show", {"+Front", "-Behind", "-Front", "-Top"}));
}

TEST_F(PhSceneFlowWireTest, WhatASceneIsGivenIsTheStates) {
  for (const auto &[state, scene] :
       {std::pair{"One", "Left"}, std::pair{"Two", "Right"}}) {
    put(state, "Show");
    put(state, scene);
    wire(state, scene, "Back");
  }
  edit([&](PhSceneFlow &flow) {
    const PhSceneFlowPlan plan = flow.read();
    ASSERT_EQ(plan.states.size(), 2u);
    EXPECT_EQ(plan.states[0].scenes,
              (std::vector{assetId("Show"), assetId("Left")}))
        << "a Scene node is enough to have it play";
    ASSERT_EQ(plan.states[0].wires.size(), 1u);
    EXPECT_EQ(plan.states[0].wires[0].from, assetId("Left"));
    EXPECT_EQ(plan.states[0].wires[0].picture.canvasId, canvases["Left"]);
    EXPECT_EQ(plan.states[0].wires[0].to, assetId("Show"));
    EXPECT_EQ(plan.states[0].wires[0].input, inputs["Back"]);
  });

  play();
  ASSERT_TRUE(until([&] { return isOn("One") && given("Back") == "Left"; }));
  EXPECT_EQ(given("Front"), "") << "nothing is wired to it";
  ASSERT_TRUE(until([&] { return edgeTo("Back").has_value(); }));
  EXPECT_EQ(edgeTo("Back")->upstreamSceneId, scenes.getSceneId(path("Left")));
  EXPECT_EQ(edgeTo("Back")->downstreamSceneId, scenes.getSceneId(path("Show")));

  // The same scene goes on, with another picture.
  const std::string show = scenes.getSceneId(path("Show"));
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] {
    const std::string now = given("Back");
    EXPECT_TRUE(now == "Left" || now == "Right") << now;
    return isOn("Two") && now == "Right";
  }));
  EXPECT_EQ(scenes.getSceneId(path("Show")), show);
  EXPECT_EQ(stateOf("Show"), State::Running);
  EXPECT_TRUE(until([&] {
    const auto edge = edgeTo("Back");
    return edge && edge->upstreamSceneId == scenes.getSceneId(path("Right"));
  }));
  director.end(flowId);
  EXPECT_TRUE(until([&] { return !director.isBusy(); }));
}

// A state's own wire to the same input comes before it.
TEST_F(PhSceneFlowWireTest, WhatIsAlwaysOnGivesItsPicturesToo) {
  edit([&](PhSceneFlow &flow) {
    flow.graph().createNode("AlwaysOnNode")->setName("Always");
  });
  put("Always", "Left");
  put("Always", "Show");
  wire("Always", "Left", "Back");
  wire("Always", "Left", "Front");
  put("Two", "Show");
  put("Two", "Right");
  wire("Two", "Right", "Back");
  play();
  ASSERT_TRUE(until([&] { return isOn("One") && given("Back") == "Left"; }));
  EXPECT_EQ(given("Front"), "Left");
  director.goTo("Two", flowId);
  ASSERT_TRUE(until([&] { return isOn("Two") && given("Back") == "Right"; }));
  EXPECT_EQ(given("Front"), "Left");
}

TEST_F(PhSceneFlowWireTest, AWireSaysWhetherItIsWaitedFor) {
  put("One", "Show");
  put("One", "Left");
  wire("One", "Left", "Back", PhSceneWireSync::Latest);
  play();
  ASSERT_TRUE(until([&] { return isOn("One") && edgeTo("Back"); }));
  EXPECT_EQ(edgeTo("Back")->policy, PhSceneSyncPolicy::Latest);
  EXPECT_FALSE(edgeTo("Back")->latestReason.empty());
  const auto untilIs = [&](PhSceneSyncPolicy policy) {
    return until([&] {
      const auto edge = edgeTo("Back");
      return edge && edge->policy == policy;
    });
  };
  const auto set = [&](PhSceneWireSync sync) {
    edit([&](PhSceneFlow &flow) {
      nodeIn(flow, "One", "Show")->setSync("Back", sync);
    });
  };
  set(PhSceneWireSync::Auto);
  EXPECT_TRUE(untilIs(PhSceneSyncPolicy::Wait));
  // At another rate it is not waited for, but where that is asked for.
  inScene("Left", [](PhSceneComposite &scene) {
    scene.setFrameRate(PhFrameRate::Fps_Custom);
    scene.setCustomFrameRate(25.0f);
  });
  EXPECT_TRUE(untilIs(PhSceneSyncPolicy::Latest));
  set(PhSceneWireSync::Wait);
  EXPECT_TRUE(untilIs(PhSceneSyncPolicy::Wait));
}

// It is put together with its scenes open, and looks as it will.
TEST_F(PhSceneFlowWireTest, ItIsSeenBeforeItPlays) {
  put("One", "Show");
  put("One", "Left");
  wire("One", "Left", "Back");
  for (const char *name : {"Left", "Show"})
    scenes.openSceneAsset(path(name));
  EXPECT_TRUE(until([&] { return given("Back") == "Left"; }));
  edit([&](PhSceneFlow &flow) {
    PhGraphContainer &inside = setNamed(flow, "One").container();
    inside.removeConnection(inside.connections().front());
  });
  EXPECT_TRUE(until([&] { return given("Back").empty(); }));
}

TEST_F(PhSceneFlowWireTest, AWiredPinStaysWhenItsLayerIsGone) {
  put("One", "Show");
  put("One", "Left");
  wire("One", "Left", "Back");
  scenes.openSceneAsset(path("Show"));
  std::unique_ptr<PhSceneNode> gone;
  const auto take = [&](PhSceneComposite &scene) {
    PhLayer *canvas = scene.rootLayer()->children().front();
    gone = canvas->takeChildNode(canvas->children().front());
  };
  const auto putBack = [&](PhSceneComposite &scene) {
    scene.rootLayer()->children().front()->insertChildNode(std::move(gone), 0);
  };
  std::string port;
  const auto said = [&] {
    std::string message;
    edit([&](PhSceneFlow &flow) {
      PhFlowSceneNode *show = nodeIn(flow, "One", "Show");
      message = show->status().message;
      if (PhGraphPort *back = show->findInput("Back"))
        port = back->id();
    });
    return message;
  };
  said();
  const std::string before = port;
  inScene("Show", take);
  EXPECT_TRUE(
      until([&] { return said().find("Back") != std::string::npos; }, 10s));
  // Unwired it goes, and comes back as the same one.
  edit([&](PhSceneFlow &flow) {
    PhGraphContainer &inside = setNamed(flow, "One").container();
    inside.removeConnection(inside.connections().front());
  });
  EXPECT_TRUE(untilPins("One", "Show", {"+Main", "-Front"}));
  inScene("Show", putBack);
  EXPECT_TRUE(untilPins("One", "Show", {"+Main", "-Back", "-Front"}));
  port.clear();
  EXPECT_EQ(said(), "");
  EXPECT_EQ(port, before);
}

TEST_F(PhSceneFlowWireTest, WhatIsInAStateIsSaved) {
  put("One", "Show");
  put("One", "Left");
  wire("One", "Left", "Front", PhSceneWireSync::Wait);
  edit([&](PhSceneFlow &flow) {
    auto program = std::make_shared<PhFlowProgramNode>();
    auto *in = program->findInput("picture");
    PhSceneSetNode &one = setNamed(flow, "One");
    flow.graph().addNodeToGroup(one.id(), std::move(program));
    EXPECT_TRUE(one.container().connect(
        nodeIn(flow, "One", "Show")->findOutput("Main"), in));
  });
  PhSceneFlowPlan before;
  edit([&](PhSceneFlow &flow) { before = flow.read(); });
  ASSERT_EQ(before.states[0].wires.size(), 1u);
  EXPECT_EQ(before.states[0].picture, canvases["Show"]);
  ASSERT_TRUE(scenes.saveSceneAsset(path("Flow")));
  ASSERT_TRUE(scenes.unregisterScene(path("Flow")));
  flowId = scenes.openSceneAsset(path("Flow"));
  ASSERT_FALSE(flowId.empty());
  edit([&](PhSceneFlow &flow) { EXPECT_EQ(flow.read(), before); });
}

TEST_F(PhSceneFlowWireTest, ItSaysWhatDoesNothing) {
  put("One", "Show");
  edit([&](PhSceneFlow &flow) {
    nodeIn(flow, "One", "Show")->setName("Again");
  });
  put("One", "Show");
  ASSERT_TRUE(untilPins("One", "Show", {"+Main", "-Back", "-Front"}));
  ASSERT_TRUE(untilPins("One", "Again", {"+Main", "-Back", "-Front"}));
  edit([&](PhSceneFlow &flow) {
    PhFlowSceneNode *show = nodeIn(flow, "One", "Show");
    EXPECT_TRUE(setNamed(flow, "One")
                    .container()
                    .connect(nodeIn(flow, "One", "Again")->findOutput("Main"),
                             show->findInput("Back")));
    EXPECT_TRUE(flow.read().states[0].wires.empty());
    EXPECT_EQ(show->status().severity, PhSeverity::Warning)
        << "it cannot draw with itself";
    // Outside of any state.
    auto outside = std::make_shared<PhFlowSceneNode>();
    auto *node = outside.get();
    flow.graph().addNodeToGroup("", std::move(outside));
    flow.read();
    EXPECT_EQ(node->status().severity, PhSeverity::Warning);
  });
}
