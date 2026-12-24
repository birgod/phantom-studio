// A Cue Grid: one track gives way to another on one sample, on a line of the
// music, and goes on by itself as its cells say.
//
// The mixer is pulled through a null device by hand, so the test decides when
// time passes and reads the speakers sample by sample.

#include "scene/PhCueGridPlayer.hpp"
#include <PhEngine.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/control/PhCueGridResource.hpp>
#include <resource/control/PhSnapshotsResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhAudioPlayerLayerComponent.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhCueGridNodes.hpp>

#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kBlock = 256;

PhCueCell plays(const PhLayer *layer, PhCueNext next = {}) {
  PhCueCell cell;
  cell.kind = PhCueCellKind::Play;
  cell.target = layer->id();
  cell.next = std::move(next);
  return cell;
}
PhCueCell stops() {
  PhCueCell cell;
  cell.kind = PhCueCellKind::Stop;
  return cell;
}
PhCueRow rowOf(std::string name, std::vector<PhCueCell> cells,
               PhCueNext next = {}) {
  PhCueRow row;
  row.name = std::move(name);
  row.cells = std::move(cells);
  row.next = std::move(next);
  return row;
}

} // namespace

class PhCueGridTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->outputDevice());
    ASSERT_NE(device, nullptr);
    rate = server->sampleRate();
    channels = device->format().channels;
    grid = std::make_shared<PhCueGridResource>();
    server->music().stop();
    server->music().setTempo(120.0);
    server->music().setTimeSignature(4, 4);
  }
  void TearDown() override {
    if (player)
      player->end();
    if (scene.sceneState() != PhScene::SceneState::Stopped)
      scene.stop();
    scene.unload();
    server->music().stop();
  }

  // A layer that sounds as one value, so that what is heard says who plays.
  PhLayer *sound(const std::string &name, float value, double seconds,
                 bool loop, PhLayer *parent = nullptr) {
    auto pcm = std::make_shared<std::vector<float>>(
        static_cast<size_t>(std::llround(seconds * rate)), value);
    auto clip = std::make_shared<PhAudioClipResource>();
    clip->setClip(std::make_shared<PhAudioClip>(std::move(pcm), 1, rate));
    auto component = std::make_shared<PhAudioPlayerLayerComponent>();
    component->setClip(PhRef<PhAudioClipResource>(clip));
    component->setLoop(loop);
    PhLayer *layer =
        parent ? parent->createChild(name) : scene.createLayer(name);
    layer->addComponent(component);
    return layer;
  }
  static PhTransport &transportOf(PhLayer *layer) {
    return *layer->getComponent<PhAudioPlayerLayerComponent>()->transport();
  }

  void begin(std::vector<PhCueTrack> tracks, std::vector<PhCueRow> rows) {
    PhCueLayout layout;
    layout.tracks = std::move(tracks);
    layout.rows = std::move(rows);
    grid->setLayout(layout);
    owner = scene.createLayer("Owner");
    scene.load();
    scene.start();
    player = std::make_unique<PhCueGridPlayer>(*owner);
    ASSERT_TRUE(player->begin(grid));
    // What a player starts by itself with the scene is not the grid's.
    go(0.02);
    played.clear();
  }

  // A frame at 60 a second, and what is heard meanwhile.
  void frame() {
    scene.update(1.0 / 60.0);
    for (const int row : player->step(server->mixTime() + 0.1))
      rows.push_back(row);
    owed += rate / 60.0;
    for (; owed >= kBlock; owed -= kBlock) {
      const int64_t first = server->mixFrame();
      device->pump(kBlock);
      for (int f = 0; f < kBlock; ++f)
        played.emplace_back(
            first + f, device->buffer()[static_cast<size_t>(f) * channels]);
    }
  }
  void go(double seconds) {
    const int64_t end = server->mixFrame() + std::llround(seconds * rate);
    while (server->mixFrame() < end)
      frame();
  }

  float heardAt(int64_t at) const {
    for (const auto &[frame, value] : played)
      if (frame == at)
        return value;
    return NAN;
  }
  // The first frame that sounds like this, or -1.
  int64_t firstOf(float value, int64_t after = 0) const {
    for (const auto &[frame, one] : played)
      if (frame >= after && std::abs(one - value) < 1e-4f)
        return frame;
    return -1;
  }
  int64_t frameOf(double quarter) const {
    const auto at = server->music().momentOf(quarter);
    return at ? std::llround(*at * rate) : -1;
  }

  PhAudioServer *server = nullptr;
  PhNullAudioDevice *device = nullptr;
  int rate = 0;
  int channels = 0;
  double owed = 0.0;
  std::vector<std::pair<int64_t, float>> played;
  std::vector<int> rows; // that began

  PhSceneComposite scene;
  PhLayer *owner = nullptr;
  std::shared_ptr<PhCueGridResource> grid;
  std::unique_ptr<PhCueGridPlayer> player;
};

// What waits plays on until its line, and what takes over begins there: not a
// sample is missing in between.
TEST_F(PhCueGridTest, OneCellGivesWayToAnotherOnTheLine) {
  PhLayer *a = sound("A", 0.1f, 0.5, true);
  PhLayer *b = sound("B", 0.4f, 0.5, true);
  begin({{"Music", ""}}, {rowOf("One", {plays(a)}), rowOf("Two", {plays(b)})});
  EXPECT_FALSE(transportOf(a).isPlaying()) << "told when, from now on";
  server->music().playAt(0.0, server->mixTime() + 0.05);
  go(0.1);
  grid->launchCell(0, 0);
  go(0.3);
  EXPECT_EQ(grid->state()->tracks[0].waiting, 0);
  EXPECT_EQ(grid->state()->tracks[0].row, -1);
  EXPECT_EQ(firstOf(0.1f), -1);
  go(2.0);
  const int64_t first = frameOf(4.0);
  EXPECT_EQ(firstOf(0.1f), first);
  EXPECT_EQ(grid->state()->tracks[0].row, 0);
  EXPECT_EQ(grid->state()->tracks[0].waiting, -1);

  grid->launchCell(0, 1);
  go(2.5);
  const int64_t line = frameOf(8.0);
  EXPECT_EQ(heardAt(line - 1), 0.1f);
  EXPECT_NEAR(heardAt(line + rate / 100), 0.4f, 1e-4f);
  EXPECT_GE(heardAt(line), 0.4f - 1e-4f) << "at once, the other fading out";
  EXPECT_EQ(grid->state()->tracks[0].row, 1);
  EXPECT_FALSE(transportOf(a).isPlaying());
  EXPECT_TRUE(rows.empty()) << "a cell is no row";
}

TEST_F(PhCueGridTest, ARowStartsItsCellsTogetherAndLeavesTheOthers) {
  PhLayer *a = sound("A", 0.1f, 0.5, true);
  PhLayer *b = sound("B", 0.2f, 0.5, true);
  PhLayer *c = sound("C", 0.4f, 0.5, true);
  begin({{"One", ""}, {"Two", ""}},
        {rowOf("Verse", {plays(a), plays(b)}), rowOf("Break", {plays(c), {}}),
         rowOf("End", {stops(), stops()})});
  server->music().playAt(0.0, server->mixTime() + 0.05);
  go(0.1);
  EXPECT_TRUE(grid->launchRow(PhVariant(std::string("Verse"))));
  EXPECT_FALSE(grid->launchRow(PhVariant(std::string("Nowhere"))));
  go(2.4);
  EXPECT_EQ(firstOf(0.3f), frameOf(4.0));
  EXPECT_EQ(rows, std::vector<int>{0});
  grid->launchNext();
  go(2.0);
  EXPECT_NEAR(heardAt(frameOf(8.0) + rate / 100), 0.6f, 1e-4f)
      << "the second track goes on";
  EXPECT_EQ(grid->state()->row, 1);
  EXPECT_EQ(grid->state()->tracks[1].row, 0);
  grid->launch(2);
  go(2.0);
  EXPECT_EQ(heardAt(frameOf(12.0) - 1), 0.6f);
  EXPECT_EQ(heardAt(frameOf(12.0) + rate / 50), 0.0f);
  EXPECT_EQ(grid->state()->tracks[0].row, -1);
  EXPECT_EQ(rows, (std::vector<int>{0, 1, 2}));
}

// The next was made ready, and begins on the sample the first ends.
TEST_F(PhCueGridTest, WhatIsOverIsFollowedWithoutAGap) {
  PhLayer *a = sound("A", 0.1f, 0.75, false);
  PhLayer *b = sound("B", 0.4f, 0.5, false);
  begin({{"Music", "none"}}, {rowOf("One", {plays(a, {"", "next"})}),
                              rowOf("Two", {plays(b, {"", "next"})})});
  grid->launchCell(0, 0);
  go(2.4);
  const int64_t start = firstOf(0.1f);
  ASSERT_GE(start, 0);
  const int64_t second = start + std::llround(0.75 * rate);
  const int64_t third = second + rate / 2;
  for (const auto &[frame, value] : played)
    if (frame >= start && frame < second - 2)
      ASSERT_EQ(value, 0.1f) << frame - start;
    else if (frame >= second + 2 && frame < third - 2)
      ASSERT_EQ(value, 0.4f) << frame - second;
    else if (frame >= third + 2 && frame < third + rate / 2)
      ASSERT_EQ(value, 0.1f) << "round again, " << frame - third;
}

TEST_F(PhCueGridTest, ARowIsFollowedAfterItsBars) {
  PhLayer *a = sound("A", 0.1f, 0.5, true);
  PhLayer *b = sound("B", 0.4f, 0.5, true);
  // The cell's own is not asked while the row says.
  begin({{"Music", ""}},
        {rowOf("One", {plays(a, {"1/4", "stop"})}, {"1 bar", "Two"}),
         rowOf("Two", {plays(b)}, {"1/2", "stop"})});
  grid->setQuantize("");
  server->music().playAt(0.0, server->mixTime() + 0.05);
  go(0.3);
  grid->launch(0);
  go(1.0);
  const int64_t start = firstOf(0.1f);
  ASSERT_GE(start, 0);
  EXPECT_EQ(grid->state()->upcomingRow, 1);
  EXPECT_GT(grid->state()->rowProgress, 0.3);
  EXPECT_LT(grid->state()->rowProgress, 0.6);
  go(1.6);
  EXPECT_NEAR(static_cast<double>(firstOf(0.4f, start)),
              static_cast<double>(start + 2 * rate + rate / 200.0),
              rate / 200.0 + 2.0);
  EXPECT_EQ(rows, (std::vector<int>{0, 1}));
}

TEST_F(PhCueGridTest, MusicThatStandsBeginsWithTheFirst) {
  PhLayer *a = sound("A", 0.1f, 0.5, true);
  begin({{"Music", ""}}, {rowOf("One", {plays(a)})});
  PhCueLayout layout = *grid->layout();
  layout.rows[0].tempo = 100.0;
  grid->setLayout(layout);
  ASSERT_FALSE(server->music().isPlaying());
  grid->launch(0);
  go(0.5);
  EXPECT_TRUE(server->music().isPlaying());
  EXPECT_EQ(server->music().tempo(), 100.0);
  const int64_t start = firstOf(0.1f);
  ASSERT_GE(start, 0);
  EXPECT_NEAR(server->music().positionAt(static_cast<double>(start) / rate),
              0.0, 0.02);
}

TEST_F(PhCueGridTest, MusicThatStandsIsLeftWhereItIsNotToBegin) {
  PhLayer *a = sound("A", 0.1f, 0.5, true);
  begin({{"Music", ""}}, {rowOf("One", {plays(a)})});
  grid->setStartsMusic(false);
  grid->launch(0);
  go(0.5);
  EXPECT_FALSE(server->music().isPlaying());
  EXPECT_GE(firstOf(0.1f), 0) << "there is no line to wait for";
}

// Two takes of one thing: the second is as far along as the first was.
TEST_F(PhCueGridTest, ACellMayBeginWhereTheOneBeforeWas) {
  PhLayer *a = sound("A", 0.1f, 5.0, false);
  PhLayer *b = sound("B", 0.4f, 5.0, false);
  PhCueCell second = plays(b);
  second.keepsPlace = true;
  begin({{"Take", "none"}}, {rowOf("One", {plays(a)}), rowOf("Two", {second})});
  grid->launchCell(0, 0);
  go(1.0);
  const int64_t start = firstOf(0.1f);
  ASSERT_GE(start, 0);
  grid->launchCell(0, 1);
  go(0.5);
  ASSERT_GE(firstOf(0.4f), 0);
  const double now = server->mixTime();
  EXPECT_NEAR(transportOf(b).positionAt(now),
              now - static_cast<double>(start) / rate, 1.5 / rate);
}

TEST_F(PhCueGridTest, ACellBeginsWhereItSays) {
  PhLayer *a = sound("A", 0.1f, 5.0, false);
  PhCueCell cell = plays(a);
  cell.from = "2.5";
  begin({{"Music", "none"}}, {rowOf("One", {cell})});
  grid->launchCell(0, 0);
  go(0.5);
  const int64_t start = firstOf(0.1f);
  ASSERT_GE(start, 0);
  const double now = server->mixTime();
  EXPECT_NEAR(transportOf(a).positionAt(now),
              2.5 + now - static_cast<double>(start) / rate, 1.5 / rate);
}

// What is in a Switcher is seen as it is heard, and is not wound back for it.
TEST_F(PhCueGridTest, ASwitcherShowsWhatPlays) {
  PhLayer *screen = scene.createLayer("Screen");
  auto switcher = std::make_shared<PhSwitcherLayerComponent>();
  switcher->setTransition(PhTransition::Cut);
  screen->addComponent(switcher);
  PhLayer *a = sound("A", 0.1f, 5.0, false, screen);
  PhLayer *b = sound("B", 0.4f, 5.0, false, screen);
  PhLayer *still = screen->createChild("Still");
  PhCueCell late = plays(b);
  late.from = "1";
  begin({{"Picture", "none"}},
        {rowOf("One", {plays(a)}), rowOf("Two", {late}),
         rowOf("Three", {plays(still)}), rowOf("Four", {stops()})});
  switcher->setIndex(2);
  grid->launchCell(0, 0);
  go(0.5);
  EXPECT_EQ(switcher->selectedChild(), a);
  EXPECT_GE(firstOf(0.1f), 0);
  grid->launchCell(0, 1);
  go(0.5);
  EXPECT_EQ(switcher->selectedChild(), b);
  // The other goes away over it for 5 ms.
  const int64_t start = firstOf(0.4f) - rate / 200;
  ASSERT_GE(start, 0);
  EXPECT_GE(heardAt(start), 0.4f);
  const double now = server->mixTime();
  EXPECT_NEAR(transportOf(b).positionAt(now),
              1.0 + now - static_cast<double>(start) / rate, 1.5 / rate);
  grid->launchCell(0, 2);
  go(0.5);
  EXPECT_EQ(switcher->selectedChild(), still) << "a picture plays nothing";
  EXPECT_FALSE(transportOf(b).isPlaying());
  grid->launchCell(0, 3);
  go(0.5);
  EXPECT_EQ(switcher->selectedChild(), nullptr);
}

// Where the picture goes over into the next, the one before plays until it is
// gone.
TEST_F(PhCueGridTest, WhatFadesPlaysUntilItIsOutOfSight) {
  PhLayer *screen = scene.createLayer("Screen");
  auto switcher = std::make_shared<PhSwitcherLayerComponent>();
  switcher->setDuration(0.5);
  screen->addComponent(switcher);
  PhLayer *a = sound("A", 0.1f, 5.0, true, screen);
  PhLayer *b = sound("B", 0.4f, 5.0, true, screen);
  begin({{"Picture", "none"}},
        {rowOf("One", {plays(a)}), rowOf("Two", {plays(b)})});
  grid->launchCell(0, 0);
  go(1.0);
  grid->launchCell(0, 1);
  go(0.4);
  EXPECT_TRUE(transportOf(a).isPlaying());
  EXPECT_TRUE(transportOf(b).isPlaying());
  go(0.6);
  EXPECT_FALSE(transportOf(a).isPlaying());
  EXPECT_TRUE(transportOf(b).isPlaying());
}

TEST_F(PhCueGridTest, ACellRecallsASnapshot) {
  auto variables = std::make_shared<PhVariablesResource>();
  variables->setName("Show");
  variables->setVariables({"level: number = 0"});
  auto snapshots = std::make_shared<PhSnapshotsResource>();
  snapshots->setRemembers({"@Show.level"});
  variables->setValue("level", PhVariant(1.0));
  ASSERT_TRUE(snapshots->store("Up")) << snapshots->status().message;
  variables->setValue("level", PhVariant(0.0));
  grid->setSnapshots(PhRef<PhSnapshotsResource>(snapshots));
  PhCueCell cell;
  cell.kind = PhCueCellKind::Recall;
  cell.snapshot = "Up";
  PhCueCell wrong = cell;
  wrong.snapshot = "Nothing";
  begin({{"Light", "none"}}, {rowOf("One", {cell}), rowOf("Two", {wrong})});
  grid->launchCell(0, 0);
  go(0.5);
  EXPECT_EQ(phValueText(variables->value("level")), "1");
  EXPECT_EQ(player->error(), "");
  grid->launchCell(0, 1);
  go(0.5);
  EXPECT_NE(player->error(), "");
  EXPECT_EQ(grid->state()->tracks[0].error, player->error());
}

TEST_F(PhCueGridTest, ACellWhosePlayerIsGoneSaysSo) {
  PhCueCell cell;
  cell.kind = PhCueCellKind::Play;
  cell.target = "gone";
  begin({{"One", "none"}}, {rowOf("One", {cell})});
  grid->launchCell(0, 0);
  go(0.5);
  EXPECT_NE(grid->state()->tracks[0].error, "");
}

// The same show twice, and another with another number.
TEST_F(PhCueGridTest, ChanceComesOutTheSameWithTheSameSeed) {
  std::vector<PhCueRow> lines;
  for (const char *name : {"A", "B", "C", "D"})
    lines.push_back(rowOf(name, {}, {"0.06 s", "other"}));
  const auto show = [&](int seed) {
    rows.clear();
    grid->setSeed(seed);
    player = nullptr;
    begin({{"One", ""}}, lines);
    server->music().playAt(0.0, server->mixTime());
    grid->launch(0);
    go(6.0);
    const std::vector<int> all(
        rows.begin(), rows.begin() + std::min<size_t>(rows.size(), 20));
    scene.stop();
    return all;
  };
  const auto first = show(1);
  ASSERT_EQ(first.size(), 20u);
  EXPECT_EQ(std::set<int>(first.begin(), first.end()).size(), 4u);
  for (size_t i = 1; i < first.size(); ++i)
    EXPECT_NE(first[i], first[i - 1]);
  EXPECT_EQ(show(1), first);
  EXPECT_NE(show(2), first);
}

// What is edited while it plays goes on playing.
TEST_F(PhCueGridTest, AGridMayBeEditedWhileItPlays) {
  PhLayer *a = sound("A", 0.1f, 0.5, true);
  PhLayer *b = sound("B", 0.4f, 0.5, true);
  begin({{"One", "none"}, {"Two", "none"}},
        {rowOf("Verse", {plays(a), plays(b)})});
  grid->launch(0);
  go(0.5);
  EXPECT_NEAR(played.back().second, 0.5f, 1e-4f);
  PhCueLayout layout = *grid->layout();
  layout.rows.insert(layout.rows.begin(), rowOf("Intro", {}));
  grid->setLayout(layout);
  go(0.1);
  EXPECT_EQ(grid->state()->row, 1);
  EXPECT_EQ(grid->state()->tracks[0].row, 1);
  EXPECT_NEAR(played.back().second, 0.5f, 1e-4f);
  layout.tracks.pop_back();
  grid->setLayout(layout);
  go(0.1);
  EXPECT_NEAR(played.back().second, 0.1f, 1e-4f);
}

TEST_F(PhCueGridTest, OnlyOneMayPlayAGrid) {
  begin({{"One", ""}}, {rowOf("A", {})});
  PhCueGridPlayer other(*owner);
  EXPECT_FALSE(other.begin(grid));
  player->end();
  EXPECT_FALSE(grid->state()->isRunning);
  EXPECT_TRUE(other.begin(grid));
}

TEST_F(PhCueGridTest, ANodePlaysItAndAnotherHearsOfIt) {
  PhCueLayout layout;
  layout.tracks = {{"One", ""}};
  layout.rows = {rowOf("Verse", {}), rowOf("Break", {})};
  grid->setLayout(layout);
  grid->setQuantize("");
  player = std::make_unique<PhCueGridPlayer>(scene); // unused

  PhGraphScene graph;
  auto *node = static_cast<PhCueGridNode *>(
      graph.graph().addNode(std::make_shared<PhCueGridNode>()));
  node->setGrid(PhRef<PhCueGridResource>(grid));
  auto *breaks = static_cast<PhCueGridRowNode *>(
      graph.graph().addNode(std::make_shared<PhCueGridRowNode>()));
  breaks->setGrid(PhRef<PhCueGridResource>(grid));
  breaks->setRow("Break");
  graph.load();
  graph.start();
  const auto run = [&] {
    for (int i = 0; i < 20; ++i) {
      graph.update(1.0 / 60.0);
      frame();
    }
  };
  run();
  const auto pulses = [](PhGraphNode *of) {
    return of->findOutput("started")->revision();
  };
  const uint64_t before = pulses(node), quiet = pulses(breaks);
  node->findInput("row")->setValue(PhVariant(std::string("Verse")));
  node->findInput("launch")->setValue(PhVariant(uint64_t{1}));
  run();
  EXPECT_GT(pulses(node), before);
  EXPECT_EQ(phValueText(node->findOutput("name")->value()), "Verse");
  EXPECT_EQ(pulses(breaks), quiet);
  node->findInput("next")->setValue(PhVariant(uint64_t{1}));
  run();
  EXPECT_EQ(phValueText(node->findOutput("number")->value()), "2");
  EXPECT_GT(pulses(breaks), quiet);
  EXPECT_TRUE(breaks->findOutput("playing")->value().toBool());
  node->findInput("row")->setValue(PhVariant(std::string("Nowhere")));
  node->findInput("launch")->setValue(PhVariant(uint64_t{2}));
  run();
  EXPECT_NE(phValueText(node->findOutput("error")->value()), "");
  graph.stop();
  EXPECT_FALSE(grid->state()->isRunning);
}

TEST(PhCueLayoutTest, IsSavedAsPlainValues) {
  PhCueLayout layout;
  layout.tracks = {{"Picture", ""}, {"Light", "none"}};
  PhCueCell play;
  play.kind = PhCueCellKind::Play;
  play.target = "id";
  play.from = "Chorus";
  play.keepsPlace = true;
  play.next = {"4 bars", "next:3, any"};
  PhCueCell recall;
  recall.kind = PhCueCellKind::Recall;
  recall.name = "Warm light";
  recall.snapshot = "Warm";
  recall.duration = 1.5;
  layout.rows = {rowOf("Verse", {play, {}}, {"8 bars", "Break"}),
                 rowOf("Break", {{}, recall})};
  layout.rows[1].tempo = 96.0;
  const std::string json = phValueJson(layout.toValue());
  const auto read = phValueFromJson(json);
  ASSERT_TRUE(read);
  EXPECT_EQ(PhCueLayout::from(*read), layout) << json;
  // Rows of what is no layout are none.
  EXPECT_TRUE(PhCueLayout::from(PhVariant(3.0)).rows.empty());

  EXPECT_EQ(layout.rowOf(PhVariant(std::string("Break"))), 1);
  EXPECT_EQ(layout.rowOf(PhVariant(2.0)), 1);
  EXPECT_EQ(layout.rowOf(PhVariant(3.0)), -1);
  EXPECT_EQ(layout.rowOf(PhVariant(std::string("1"))), 0);
  EXPECT_EQ(layout.cell(1, 0), nullptr) << "leaves the track as it is";
}

TEST(PhCueLayoutTest, ChoicesHaveTheirWeights) {
  const auto choices = phCueChoices(" next:3, any ,Part: two:0.5, never:0,");
  ASSERT_EQ(choices.size(), 3u);
  EXPECT_EQ(choices[0].what, "next");
  EXPECT_EQ(choices[0].weight, 3.0);
  EXPECT_EQ(choices[1].what, "any");
  EXPECT_EQ(choices[1].weight, 1.0);
  EXPECT_EQ(choices[2].what, "Part: two");
  EXPECT_EQ(choices[2].weight, 0.5);
  EXPECT_TRUE(phCueChoices("").empty());
}
