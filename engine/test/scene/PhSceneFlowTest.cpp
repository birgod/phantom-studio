#include <PhEngine.hpp>
#include <animation/PhTimeline.hpp>
#include <asset/PhAssetServer.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphConnection.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhFilePath.hpp>
#include <output/PhOutputBindings.hpp>
#include <output/PhOutputServer.hpp>
#include <output/PhOutputTarget.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/output/PhOutputResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhTimelineComponent3d.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/graph/PhSceneFlow.hpp>
#include <scene/graph/nodes/states/PhSceneFlowNodes.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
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
          status = dynamic_cast<PhSceneFlowNode &>(*each).status();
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
    twoStates(flow).two->setOnLeave(PhSceneLeave::Close);
  });
  ASSERT_TRUE(scenes.saveSceneAsset(path("Flow")));
  ASSERT_TRUE(scenes.unregisterScene(path("Flow")));
  flowId = scenes.openSceneAsset(path("Flow"));
  ASSERT_FALSE(flowId.empty());
  edit([&](PhSceneFlow &flow) {
    EXPECT_EQ(flow.graph().nodeCount(), 3u) << "nothing of a new one beside it";
    EXPECT_EQ(flow.graph().connectionCount(), 1u);
    const PhSceneFlowPlan plan = flow.read();
    ASSERT_EQ(plan.states.size(), 2u);
    EXPECT_EQ(plan.states[0].scenes, std::vector{assetId("One")});
    EXPECT_EQ(plan.states[1].onLeave, PhSceneLeave::Close);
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
