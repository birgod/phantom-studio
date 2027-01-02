// A Scene Flow on several machines of a show. The other machine is a group of
// its own, by a clock far from this one's.

#include "PhEngine.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhHostClock.hpp"
#include "graph/PhGraph.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhShowFlows.hpp"
#include "network/PhShowGroupServer.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "network/PhUdpSocket.hpp"
#include "os/PhFilePath.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/graph/PhSceneFlow.hpp"
#include "scene/graph/nodes/states/PhSceneFlowNodes.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr int64_t kSecond = 1'000'000'000;
constexpr const char *kFlow = "assets://Flow.asset";

// This machine's, but 80 s behind.
int64_t there() { return PhHostClock::now() - 80 * kSecond; }

class PhShowFlowTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    config.secrets[PhShowGroupSettings::kSecret] = "swan";
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("PhShowFlowTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root)), nullptr);
    for (const char *name : {"One", "Two"})
      ASSERT_TRUE(assets.createAsset("Scene3d", path(name)));
    ASSERT_TRUE(assets.createAsset("SceneFlow", path("Flow")));
    flowId = scenes.openSceneAsset(path("Flow"));
    ASSERT_FALSE(flowId.empty());
    edit([&](PhSceneFlow &flow) {
      for (PhGraphNode *node : flow.graph().nodes())
        if (auto *state = dynamic_cast<PhSceneStateNode *>(node)) {
          state->setName("One");
          state->setScenes({assets.assetByPath(path("One")).id});
          one = state->id();
        }
      auto *state = dynamic_cast<PhSceneStateNode *>(
          flow.graph().createNode("SceneStateNode"));
      state->setName("Two");
      state->setScenes({assets.assetByPath(path("Two")).id});
      two = state->id();
    });
    PhUdpSocket socket;
    socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    settings->port = socket.localEndpoint().port();
    settings->machine = "Here";
  }
  void TearDown() override {
    settings->role = PhShowRole::Off;
    until([&] { return show.state() == PhShowGroupState::Off; });
    scenes.closeAllScenes();
    engine.closeProject();
    std::error_code ignored;
    fs::remove_all(root, ignored);
  }

  std::string path(const std::string &name) const {
    return PhFilePath::toUtf8(root / "assets" / (name + ".asset"));
  }
  void edit(const std::function<void(PhSceneFlow &)> &work) {
    scenes.findRuntimeForSceneId(flowId)->runTaskSync(
        [&](PhScene &scene) { work(dynamic_cast<PhSceneFlow &>(scene)); });
  }
  // From One to Two by itself, so long after One was entered.
  void leadOn(double seconds) {
    edit([&](PhSceneFlow &flow) {
      PhGraph &graph = flow.graph();
      auto *way = dynamic_cast<PhSceneTransitionNode *>(
          graph.createNode("SceneTransitionNode"));
      way->setWhen(PhSceneTransitionWhen::After);
      way->setSeconds(seconds);
      EXPECT_TRUE(graph.connectByPortNames(graph.findNodeRecursive(one),
                                           "onward", way, "from"));
      EXPECT_TRUE(graph.connectByPortNames(
          way, "to", graph.findNodeRecursive(two), "enter"));
    });
  }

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

  void joinAs(PhShowRole role) {
    PhShowGroup::Options options;
    options.role =
        role == PhShowRole::Leader ? PhShowRole::Follower : PhShowRole::Leader;
    options.name = "There";
    options.passphrase = "swan";
    options.port = settings->port;
    options.clock = there;
    other = std::make_unique<PhShowGroup>(options);
    settings->role = role;
    ASSERT_TRUE(until([&] {
      return role == PhShowRole::Leader
                 ? other->state() == PhShowGroupState::Following
                 : show.state() == PhShowGroupState::Following;
    }));
  }
  // The other machine's flow plays, and goes there.
  void tell(const PhSceneFlowLead &lead) {
    PhShowScene scene;
    scene.path = kFlow;
    scene.key = phShowKey(scene.path);
    scene.state = PhShowScene::State::Running;
    scene.run = 1;
    scene.atNs = there();
    other->publish(scene);
    ASSERT_TRUE(
        other->share(PhShowFlows::keyOf(kFlow), PhShowFlows::toBytes(lead, 0)));
  }
  // What this machine says of its own, by the other's clock.
  std::optional<PhSceneFlowLead> heard() const {
    for (const PhShowValues &values : other->shared())
      if (values.key == PhShowFlows::keyOf(kFlow))
        return PhShowFlows::fromBytes(*values.bytes, 0);
    return std::nullopt;
  }

  bool isOn(const std::string &state) const {
    const auto info = director.find(flowId);
    return info && info->state == state;
  }
  bool plays(const std::string &name) const {
    return scenes.findSceneStateForId(scenes.getSceneId(path(name))) ==
           PhScene::SceneState::Running;
  }

  PhEngine &engine = PhEngine::instance();
  PhAssetServer &assets = engine.getSubsystem<PhAssetServer>();
  PhSceneServer &scenes = engine.getSubsystem<PhSceneServer>();
  PhSceneDirector &director = engine.getSubsystem<PhSceneDirector>();
  PhShowGroupServer &show = engine.getSubsystem<PhShowGroupServer>();
  PhShowGroupSettings *settings =
      PhSettingsServer::section<PhShowGroupSettings>();
  fs::path root;
  std::string flowId, one, two;
  std::unique_ptr<PhShowGroup> other;
};

// What waits to be taken there waits here as well, and comes with it.
TEST_F(PhShowFlowTest, WhatIsMadeReadyIsSoOnAllOfThem) {
  joinAs(PhShowRole::Follower);
  PhSceneFlowLead lead{.stateId = one,
                       .turn = 1,
                       .isStarted = true,
                       .takenNs = there() - kSecond,
                       .heldId = two};
  tell(lead);
  const auto isReady = [&] {
    const auto info = director.find(flowId);
    return info && info->state == "One" && info->next == "Two" &&
           info->phase == PhSceneFlowPhase::Ready;
  };
  ASSERT_TRUE(until(isReady));
  EXPECT_FALSE(director.take(flowId)) << "it is led";
  lead.heldId.clear();
  tell(lead);
  ASSERT_TRUE(until([&] { return director.find(flowId)->nextId.empty(); }));
  lead.heldId = two;
  tell(lead);
  ASSERT_TRUE(until(isReady));
  tell({.stateId = two, .turn = 2, .isStarted = true, .takenNs = there()});
  EXPECT_TRUE(until([&] { return isOn("Two"); }));
}

TEST_F(PhShowFlowTest, ALeaderSaysWhatItHasReady) {
  scenes.startScene(flowId);
  joinAs(PhShowRole::Leader);
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  ASSERT_TRUE(director.prepare("Two", flowId));
  ASSERT_TRUE(until([&] {
    const auto lead = heard();
    return lead && lead->heldId == two;
  }));
  EXPECT_EQ(heard()->stateId, one) << "that is still on";
  ASSERT_TRUE(director.take(flowId));
  EXPECT_TRUE(until([&] {
    const auto lead = heard();
    return lead && lead->stateId == two && lead->heldId.empty();
  }));
}

TEST_F(PhShowFlowTest, AFollowerTakesEachStepWithItsLeader) {
  joinAs(PhShowRole::Follower);
  // Under way already when this one comes.
  tell({.stateId = one,
        .turn = 1,
        .isStarted = true,
        .takenNs = there() - 5 * kSecond});
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  EXPECT_TRUE(director.isFollowing(flowId));
  EXPECT_GE(director.find(flowId)->seconds, 5.0);
  EXPECT_FALSE(director.goTo("Two", flowId)) << "it is led";

  // Made ready there: here as well, and no further.
  tell({.stateId = two, .turn = 2});
  ASSERT_TRUE(until([&] { return director.find(flowId)->next == "Two"; }));
  pass(500ms);
  EXPECT_TRUE(isOn("One"));
  EXPECT_FALSE(plays("Two"));

  tell({.stateId = two, .turn = 2, .isStarted = true});
  ASSERT_TRUE(until([&] { return plays("Two"); }));
  pass(300ms);
  EXPECT_TRUE(isOn("One")) << "nobody said when";

  const int64_t at = there() + kSecond / 2;
  tell({.stateId = two, .turn = 2, .isStarted = true, .takenNs = at});
  ASSERT_TRUE(until([&] {
    if (there() < at - 20'000'000)
      EXPECT_TRUE(isOn("One"));
    return isOn("Two");
  }));
  const double since = static_cast<double>(there() - at) * 1e-9;
  EXPECT_NEAR(director.find(flowId)->seconds, since, 0.02);
  EXPECT_TRUE(until([&] { return !plays("One"); }));
}

// What its leader thinks better of is no longer made ready.
TEST_F(PhShowFlowTest, AFollowerGoesBackWithItsLeader) {
  joinAs(PhShowRole::Follower);
  const PhSceneFlowLead on{
      .stateId = one, .turn = 1, .isStarted = true, .takenNs = there()};
  tell(on);
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  tell({.stateId = two, .turn = 2});
  ASSERT_TRUE(until([&] { return director.find(flowId)->next == "Two"; }));
  tell(on);
  ASSERT_TRUE(until([&] { return director.find(flowId)->nextId.empty(); }));
  pass(200ms);
  EXPECT_TRUE(isOn("One"));
  EXPECT_TRUE(plays("One"));
}

TEST_F(PhShowFlowTest, ItsOwnGraphAsksForNothingUntilTheLeaderIsGone) {
  leadOn(0.3);
  joinAs(PhShowRole::Follower);
  tell({.stateId = one, .turn = 1, .isStarted = true, .takenNs = there()});
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  pass(800ms);
  EXPECT_TRUE(isOn("One"));
  EXPECT_TRUE(director.find(flowId)->nextId.empty());
  other.reset();
  ASSERT_TRUE(until([&] { return show.state() == PhShowGroupState::Alone; }));
  EXPECT_TRUE(until([&] { return isOn("Two"); })) << "the show goes on";
}

TEST_F(PhShowFlowTest, WhatDoesNotComeHereIsTriedOnce) {
  edit([&](PhSceneFlow &flow) {
    dynamic_cast<PhSceneStateNode *>(flow.graph().findNodeRecursive(two))
        ->setScenes({"gone"});
  });
  joinAs(PhShowRole::Follower);
  tell({.stateId = one, .turn = 1, .isStarted = true, .takenNs = there()});
  ASSERT_TRUE(until([&] { return isOn("One"); }));
  tell({.stateId = two, .turn = 2, .isStarted = true, .takenNs = there()});
  ASSERT_TRUE(until([&] { return !director.find(flowId)->problem.empty(); }));
  pass(300ms);
  const auto events = director.eventsSince(flowId, 0);
  EXPECT_EQ(std::ranges::count(events, PhSceneFlowEventKind::Failed,
                               &PhSceneFlowEvent::kind),
            1);
  EXPECT_TRUE(isOn("One"));
  tell({.stateId = one, .turn = 3, .isStarted = true, .takenNs = there()});
  EXPECT_TRUE(until([&] { return director.find(flowId)->problem.empty(); }));
}

// The scenes of a flow are the flow's: they are not opened for being told of.
TEST_F(PhShowFlowTest, NobodyElseStartsTheScenesOfAFlow) {
  joinAs(PhShowRole::Follower);
  PhShowScene scene;
  scene.path = "assets://Two.asset";
  scene.key = phShowKey(scene.path);
  scene.state = PhShowScene::State::Running;
  scene.run = 1;
  scene.atNs = there();
  scene.isInFlow = true;
  other->publish(scene);
  pass(700ms);
  EXPECT_TRUE(scenes.getSceneId(path("Two")).empty());
  scene.isInFlow = false;
  scene.atNs = there();
  other->publish(scene);
  EXPECT_TRUE(until([&] { return plays("Two"); }));
}

TEST_F(PhShowFlowTest, TheOneThatLeadsSaysWhenAheadOfIt) {
  scenes.startScene(flowId);
  joinAs(PhShowRole::Leader);
  ASSERT_TRUE(until([&] {
    const auto lead = heard();
    return isOn("One") && lead && lead->stateId == one && lead->takenNs != 0;
  }));
  const uint64_t before = heard()->turn;
  ASSERT_TRUE(until([&] {
    const auto scene = other->scene(phShowKey("assets://One.asset"));
    return scene && scene->state == PhShowScene::State::Running;
  }));
  EXPECT_TRUE(other->scene(phShowKey("assets://One.asset"))->isInFlow);

  ASSERT_TRUE(director.goTo("Two", flowId));
  bool wasAhead = false;
  ASSERT_TRUE(until([&] {
    const auto lead = heard();
    wasAhead = wasAhead || (lead && lead->stateId == two &&
                            lead->takenNs != 0 && isOn("One"));
    return isOn("Two") && lead && lead->stateId == two;
  }));
  EXPECT_TRUE(wasAhead);
  EXPECT_NE(heard()->turn, before);
  EXPECT_NEAR(director.find(flowId)->seconds,
              static_cast<double>(PhHostClock::now() - heard()->takenNs) * 1e-9,
              0.02);
  const auto flow = other->scene(phShowKey(kFlow));
  ASSERT_TRUE(flow);
  EXPECT_EQ(flow->state, PhShowScene::State::Running);
  EXPECT_FALSE(flow->isInFlow);

  scenes.stopScene(flowId);
  EXPECT_TRUE(until([&] { return !heard(); })) << "it is shared no more";
}

} // namespace
