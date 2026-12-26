// Scenes that play as the ones of another machine do, and are told of to it.
// The other machine is a group of its own, by a clock far from this one's.

#include "scene/PhShowPlaying.hpp"

#include "PhEngine.hpp"
#include "animation/PhTimeline.hpp"
#include "asset/PhAssetServer.hpp"
#include "audio/PhAudioClip.hpp"
#include "audio/PhMusicalClock.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "core/PhHostClock.hpp"
#include "graph/PhGraph.hpp"
#include "graph/nodes/time/PhTimeNode.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhShowBytes.hpp"
#include "network/PhShowGroupServer.hpp"
#include "network/PhShowGroupSettings.hpp"
#include "network/PhUdpSocket.hpp"
#include "os/PhFilePath.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "resource/control/PhCueGridResource.hpp"
#include "scene/PhCueGridPlayer.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhAudioPlayerLayerComponent.hpp"
#include "scene/composite/components/PhSwitcherLayerComponent.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhProject.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr int64_t kSecond = 1'000'000'000;
constexpr double kLength = 60.0;

// This machine's, but 80 s behind.
int64_t there() { return PhHostClock::now() - 80 * kSecond; }

class PhShowPlayingTest : public ::testing::Test {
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
    auto &engine = PhEngine::instance();
    show = engine.findSubsystem<PhShowGroupServer>();
    scenes = engine.findSubsystem<PhSceneServer>();
    settings = PhSettingsServer::section<PhShowGroupSettings>();
    root = fs::temp_directory_path() /
           (std::string("PhShowPlayingTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
    ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root)), nullptr);
    PhUdpSocket socket;
    socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
    settings->port = socket.localEndpoint().port();
    settings->machine = "Here";
  }
  void TearDown() override {
    settings->role = PhShowRole::Off;
    waitFor([&] { return show->state() == PhShowGroupState::Off; });
    scenes->closeAllScenes();
    PhEngine::instance().closeProject();
    fs::remove_all(root);
  }

  // As the application goes round.
  bool waitFor(const std::function<bool()> &done) {
    const auto end = std::chrono::steady_clock::now() + 10s;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::instance().update();
      std::this_thread::sleep_for(3ms);
    }
    return true;
  }
  void goOn(std::chrono::milliseconds time) {
    const auto end = std::chrono::steady_clock::now() + time;
    waitFor([&] { return std::chrono::steady_clock::now() > end; });
  }

  // How far apart they are, mostly: they go by the mix clock, which with no
  // sound device stands still for as long as a busy machine leaves the thread
  // that drives it waiting, and a moment of that says nothing. One that was put
  // in its place at such a moment makes up for it little by little, so it has
  // some seconds to get within `limit`.
  double settled(double limit, const std::function<double()> &apart) {
    const auto end = std::chrono::steady_clock::now() + 8s;
    for (;;) {
      std::vector<double> all;
      for (int i = 0; i < 101; ++i) {
        goOn(10ms);
        all.push_back(apart());
      }
      const auto middle = all.begin() + 50;
      std::ranges::nth_element(all, middle);
      if (std::abs(*middle) < limit || std::chrono::steady_clock::now() > end)
        return std::abs(*middle);
    }
  }

  std::string pathOf(const std::string &name) const {
    std::string path = PhFilePath::toUtf8(root / "assets" / name);
    std::replace(path.begin(), path.end(), '\\', '/');
    return path;
  }
  // A canvas with a timeline and a sound, both a minute long.
  void makeCanvas() {
    auto scene = std::make_shared<PhSceneComposite>();
    PhTimeline tl;
    tl.setDuration(kLength);
    timeline = std::make_shared<PhTimelineLayerComponent>();
    timeline->setTimeline(tl);
    timeline->setAutoPlay(false);
    scene->createLayer("Timeline")->addComponent(timeline);
    // At the mixer's own rate, as a clip that is loaded comes.
    const int rate =
        PhEngine::instance().getSubsystem<PhAudioServer>().sampleRate();
    auto pcm = std::make_shared<std::vector<float>>(
        static_cast<size_t>(kLength * rate), 0.0f);
    auto clip = std::make_shared<PhAudioClipResource>();
    clip->setClip(std::make_shared<PhAudioClip>(std::move(pcm), 1, rate));
    sound = std::make_shared<PhAudioPlayerLayerComponent>();
    sound->setClip(PhRef<PhAudioClipResource>(clip));
    sound->setPlayOnStart(false);
    scene->createLayer("Sound")->addComponent(sound);
    open("Canvas.asset", scene);
  }
  void open(const std::string &name, std::shared_ptr<PhScene> scene) {
    ASSERT_TRUE(scenes->registerScene(pathOf(name), scene));
    sceneId = scene->id();
    ASSERT_TRUE(scenes->loadScene(sceneId));
    runtime = scenes->findRuntimeForSceneId(sceneId);
    ASSERT_NE(runtime, nullptr);
    runtime->setThreaded(true);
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
    PhShowGroup &waits = *other;
    ASSERT_TRUE(waitFor([&] {
      return role == PhShowRole::Leader
                 ? waits.state() == PhShowGroupState::Following
                 : show->state() == PhShowGroupState::Following;
    }));
  }

  PhShowScene sceneOf(const std::string &name, PhShowScene::State state,
                      double age) const {
    PhShowScene scene;
    scene.path = "assets://" + name;
    scene.key = phShowKey(scene.path);
    scene.state = state;
    scene.run = 1;
    scene.atNs = there();
    scene.age = age;
    return scene;
  }
  static PhShowPlayhead headOf(const PhObject &object, PhPlaybackState state,
                               double position) {
    PhShowPlayhead head;
    head.key = phShowKey(object.id());
    head.state = state;
    head.atNs = there();
    head.position = position;
    return head;
  }
  PhScene::SceneState stateHere() const {
    return scenes->findSceneStateForId(sceneId).value_or(
        PhScene::SceneState::Stopped);
  }
  // How far each is from where `scene` has it, on the scene's own thread.
  struct Off {
    double timeline = 0.0;
    double sound = 0.0;
  };
  Off off(const PhShowScene &scene) const {
    Off off;
    runtime->runTaskSync([&](PhScene &) {
      const auto &player = timeline->transport();
      const int64_t now = there();
      const auto *line = dynamic_cast<PhTimelinePlayer *>(player);
      off.timeline = line->leads().time - scene.heads[0].positionAt(now);
      off.sound =
          sound->transport()->position() - scene.heads[1].positionAt(now);
    });
    return off;
  }

  PhShowGroupServer *show = nullptr;
  PhSceneServer *scenes = nullptr;
  PhShowGroupSettings *settings = nullptr;
  fs::path root;
  std::string sceneId;
  std::shared_ptr<PhSceneRuntime> runtime;
  std::shared_ptr<PhTimelineLayerComponent> timeline;
  std::shared_ptr<PhAudioPlayerLayerComponent> sound;
  std::unique_ptr<PhShowGroup> other;
};

TEST_F(PhShowPlayingTest, AFollowersSceneDoesAsTheLeadersDoes) {
  makeCanvas();
  joinAs(PhShowRole::Follower);
  using State = PhShowScene::State;
  // Under way already when this one comes.
  PhShowScene scene = sceneOf("Canvas.asset", State::Running, 20.0);
  scene.heads = {headOf(*timeline, PhPlaybackState::Playing, 20.0),
                 headOf(*sound, PhPlaybackState::Playing, 11.0)};
  other->publish(scene);
  ASSERT_TRUE(waitFor([&] {
    return stateHere() == PhScene::SceneState::Running && timeline->playing() &&
           sound->isPlaying();
  }));
  goOn(1500ms);
  const double timelineOff = settled(0.02, [&] { return off(scene).timeline; });
  const double soundOff = settled(0.06, [&] { return off(scene).sound; });
  EXPECT_LT(timelineOff, 0.02);
  // Told by the block it is in, which may be a long one.
  EXPECT_LT(soundOff, 0.06);
  RecordProperty("timelineOffMs", std::to_string(timelineOff * 1e3));
  RecordProperty("soundOffMs", std::to_string(soundOff * 1e3));

  // Moved, and held.
  scene.heads[0] = headOf(*timeline, PhPlaybackState::Playing, 40.0);
  scene.heads[1] = headOf(*sound, PhPlaybackState::Paused, 5.0);
  other->publish(scene);
  ASSERT_TRUE(waitFor([&] { return !sound->isPlaying(); }));
  goOn(200ms);
  EXPECT_LT(settled(0.02, [&] { return off(scene).timeline; }), 0.02);
  EXPECT_NEAR(off(scene).sound, 0.0, 1e-3);

  scene.state = State::Paused;
  other->publish(scene);
  EXPECT_TRUE(
      waitFor([&] { return stateHere() == PhScene::SceneState::Paused; }));
  scene.state = State::Running;
  other->publish(scene);
  EXPECT_TRUE(
      waitFor([&] { return stateHere() == PhScene::SceneState::Running; }));
  scene.state = State::Stopped;
  scene.heads.clear();
  other->publish(scene);
  EXPECT_TRUE(
      waitFor([&] { return stateHere() == PhScene::SceneState::Stopped; }));
}

// A sound that goes with the music, round a part of it: it does that here by
// itself, and is only kept where the leader's is.
TEST_F(PhShowPlayingTest, AFollowersSoundGoesWithTheMusicAsTheLeadersDoes) {
  makeCanvas();
  PhMusicalClock &music =
      PhEngine::instance().getSubsystem<PhAudioServer>().music();
  music.setTempo(130.0);
  sound->setTempo(100.0);
  sound->setLoop(true);
  sound->setLoopStart(10.0);
  sound->setLoopEnd(12.0);
  joinAs(PhShowRole::Follower);
  PhShowScene scene =
      sceneOf("Canvas.asset", PhShowScene::State::Running, 20.0);
  scene.heads = {headOf(*timeline, PhPlaybackState::Stopped, 0.0),
                 headOf(*sound, PhPlaybackState::Playing, 11.0)};
  scene.heads[1].rate = 1.3f;
  scene.heads[1].loop = true;
  other->publish(scene);
  ASSERT_TRUE(waitFor([&] { return sound->isPlaying(); }));
  goOn(1500ms);
  const double soundOff = settled(0.08, [&] {
    const double position = sound->transport()->position();
    EXPECT_GE(position, 10.0);
    EXPECT_LE(position, 12.0);
    return std::remainder(off(scene).sound, 2.0);
  });
  EXPECT_LT(soundOff, 0.08);
  EXPECT_EQ(sound->rate(), 1.0);
  EXPECT_EQ(sound->transport()->rate(), 1.0) << "the tempo is what it goes by";
  music.setTempo(120.0);
}

// A Cue Grid shows here what the leader's does; and told of from here, it is
// what a follower goes by.
TEST_F(PhShowPlayingTest, ACueGridIsAtTheSameCellAsTheLeaders) {
  auto scene = std::make_shared<PhSceneComposite>();
  PhLayer *switching = scene->createLayer("Switcher");
  auto switcher = std::make_shared<PhSwitcherLayerComponent>();
  switcher->setTransition(PhTransition::Cut);
  switcher->setIndex(-1);
  switching->addComponent(switcher);
  auto grid = std::make_shared<PhCueGridResource>();
  grid->setQuantize("");
  PhCueLayout layout;
  layout.tracks = {{"Picture", {}}};
  for (const char *name : {"One", "Two"}) {
    PhCueCell cell;
    cell.kind = PhCueCellKind::Play;
    cell.target = switching->createChild(name)->id();
    PhCueRow row;
    row.name = name;
    row.cells = {cell};
    layout.rows.push_back(row);
  }
  grid->setLayout(layout);
  open("Canvas.asset", scene);
  ASSERT_TRUE(scenes->startScene(sceneId));
  PhCueGridPlayer player(*switching);
  ASSERT_TRUE(player.begin(grid));
  const auto step = [&] {
    player.step(PhEngine::instance().getSubsystem<PhAudioServer>().mixTime());
    return true;
  };
  const uint64_t key = phShowKey("cue-grid/" + grid->id());

  joinAs(PhShowRole::Follower);
  const auto tell = [&](int row, uint32_t begun) {
    PhShowWriter bytes;
    const int64_t at = there();
    bytes.number(int32_t{row}).number(begun).number(at);
    bytes.number(uint32_t{1});
    bytes.number(int32_t{row}).number(begun).number(at);
    ASSERT_TRUE(other->share(key, bytes.take()));
  };
  tell(1, 1);
  EXPECT_TRUE(waitFor([&] { return step() && switcher->index() == 1; }));
  EXPECT_EQ(grid->state()->tracks.at(0).row, 1);
  tell(0, 2);
  EXPECT_TRUE(waitFor([&] { return step() && switcher->index() == 0; }));
  EXPECT_EQ(grid->state()->row, 0);
  tell(-1, 3);
  EXPECT_TRUE(waitFor([&] { return step() && switcher->index() == -1; }));

  other.reset();
  settings->role = PhShowRole::Off;
  ASSERT_TRUE(waitFor([&] { return show->state() == PhShowGroupState::Off; }));
  joinAs(PhShowRole::Leader);
  grid->launch(1);
  EXPECT_TRUE(waitFor([&] {
    step();
    for (const PhShowValues &values : other->shared())
      if (values.key == key && values.bytes) {
        PhShowReader bytes(*values.bytes);
        return bytes.number<int32_t>() == 1;
      }
    return false;
  }));
  EXPECT_TRUE(waitFor([&] { return step() && switcher->index() == 1; }))
      << "told of ahead of time, for it to be there in time";
  player.end();
}

TEST_F(PhShowPlayingTest, WithoutItsLeaderItPlaysOn) {
  makeCanvas();
  joinAs(PhShowRole::Follower);
  PhShowScene scene =
      sceneOf("Canvas.asset", PhShowScene::State::Running, 20.0);
  scene.heads = {headOf(*timeline, PhPlaybackState::Playing, 20.0),
                 headOf(*sound, PhPlaybackState::Playing, 11.0)};
  other->publish(scene);
  ASSERT_TRUE(waitFor([&] { return timeline->playing(); }));
  goOn(1200ms);
  other.reset();
  ASSERT_TRUE(
      waitFor([&] { return show->state() == PhShowGroupState::Alone; }));
  goOn(500ms);
  EXPECT_EQ(stateHere(), PhScene::SceneState::Running);
  EXPECT_TRUE(timeline->playing());
  EXPECT_TRUE(sound->isPlaying());
  EXPECT_LT(settled(0.03, [&] { return off(scene).timeline; }), 0.03);
}

TEST_F(PhShowPlayingTest, WhatCountsFromTheBeginningOfASceneCountsFromItThere) {
  auto scene = std::make_shared<PhGraphScene>();
  auto *time =
      dynamic_cast<PhTimeNode *>(scene->graph().createNode("TimeNode"));
  ASSERT_NE(time, nullptr);
  open("Graph.asset", scene);
  // Started by itself, as a project's scenes are at launch.
  ASSERT_TRUE(scenes->startScene(sceneId));
  joinAs(PhShowRole::Follower);
  const PhShowScene told =
      sceneOf("Graph.asset", PhShowScene::State::Running, 300.0);
  other->publish(told);
  const auto apart = [&] {
    double seconds = 0.0;
    runtime->runTaskSync(
        [&](PhScene &) { seconds = time->time() - told.ageAt(there()); });
    return seconds;
  };
  ASSERT_TRUE(waitFor([&] { return std::abs(apart()) < 1.0; }));
  goOn(1000ms);
  EXPECT_LT(settled(0.03, apart), 0.03);
}

TEST_F(PhShowPlayingTest, TheLeaderTellsWhatItsScenesDo) {
  makeCanvas();
  joinAs(PhShowRole::Leader);
  const uint64_t key = phShowKey("assets://Canvas.asset");
  const auto head = [&](const PhObject &object) {
    const auto heard = other->scene(key);
    if (heard)
      for (const PhShowPlayhead &one : heard->heads)
        if (one.key == phShowKey(object.id()))
          return one;
    return PhShowPlayhead{};
  };
  ASSERT_TRUE(waitFor([&] { return other->scene(key).has_value(); }));
  EXPECT_EQ(other->scene(key)->state, PhShowScene::State::Stopped);
  ASSERT_TRUE(scenes->startScene(sceneId));
  ASSERT_TRUE(waitFor(
      [&] { return other->scene(key)->state == PhShowScene::State::Running; }));
  const uint64_t run = other->scene(key)->run;

  runtime->runTaskSync([&](PhScene &) { timeline->play(); });
  ASSERT_TRUE(waitFor([&] { return head(*timeline).isPlaying(); }));
  goOn(500ms);
  const double apart = settled(0.02, [&] {
    const PhShowPlayhead told = head(*timeline);
    double seconds = 1.0;
    runtime->runTaskSync([&](PhScene &) {
      const auto *line =
          dynamic_cast<PhTimelinePlayer *>(timeline->transport());
      seconds =
          line->leads().time - told.positionAt(other->leaderTime(there()));
    });
    return seconds;
  });
  EXPECT_LT(apart, 0.02);

  // What the timeline plays is the timeline's.
  runtime->runTaskSync([&](PhScene &) {
    PhTimeline tl;
    PhTimelineClip clip;
    clip.reference = sound->ownerNode()->id();
    clip.duration = kLength;
    tl.addTrack(PhTimelineTrackKind::Audio).clips.push_back(clip);
    timeline->setTimeline(tl);
  });
  EXPECT_TRUE(waitFor([&] { return head(*sound).isConducted; }));

  // Started anew, it is another run.
  ASSERT_TRUE(scenes->stopScene(sceneId));
  ASSERT_TRUE(scenes->startScene(sceneId));
  EXPECT_TRUE(waitFor([&] {
    const auto heard = other->scene(key);
    return heard && heard->run != 0 && heard->run != run;
  }));
  // Closed, though it is let go of only later.
  scenes->unregisterScene(pathOf("Canvas.asset"));
  goOn(100ms);
  runtime.reset();
  EXPECT_TRUE(waitFor([&] {
    const auto heard = other->scene(key);
    return !heard || heard->state == PhShowScene::State::Closed;
  }));
}

} // namespace
