// Starting together: players given one moment of the mix clock come out on
// one sample -- whichever block they were told in, and however late.
//
// The mixer is pulled through a null device by hand, so the test decides when
// time passes and reads the speakers sample by sample.

#include <PhAudioClip.hpp>
#include <PhAudioClipResource.hpp>
#include <PhAudioPlayer.hpp>
#include <PhAudioPlayerComponent2d.hpp>
#include <PhAudioPlayerNode.hpp>
#include <PhAudioServer.hpp>
#include <PhEngine.hpp>
#include <PhGraphPort.hpp>
#include <PhGraphScene.hpp>
#include <PhManualTriggerNode.hpp>
#include <PhMediaPlayer.hpp>
#include <PhNode2d.hpp>
#include <PhNullAudioBackend.hpp>
#include <PhScene2d.hpp>
#include <PhSceneRuntime.hpp>
#include <PhSceneServer.hpp>
#include <PhTimelineComponent2d.hpp>
#include <PhTransportNode.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr int kBlock = 256;

// What a ramp clip holds at frame i: never 0, so its first frame is heard.
float rampAt(int64_t i, int sampleRate) {
  return static_cast<float>(i + 1) / static_cast<float>(sampleRate);
}

// A one-second mono clip whose every sample says where in the clip it is.
// Whatever comes out says what was playing when.
PhSharedRef<PhAudioClipResource> rampClip(int sampleRate) {
  auto pcm = std::make_shared<std::vector<float>>(sampleRate);
  for (int i = 0; i < sampleRate; ++i)
    (*pcm)[i] = rampAt(i, sampleRate);
  auto resource = std::make_shared<PhAudioClipResource>();
  resource->setClip(
      std::make_shared<PhAudioClip>(std::move(pcm), 1, sampleRate));
  return PhSharedRef<PhAudioClipResource>(resource);
}

} // namespace

class PhPlaybackSyncTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().getSubsystem<PhAudioServer>();
    ASSERT_NE(server, nullptr);
    server->registerBackend(std::make_shared<PhNullAudioBackend>());
    server->setOutputDeviceId(
        PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
    device = static_cast<PhNullAudioDevice *>(server->getOutputDevice());
    ASSERT_NE(device, nullptr);
    rate = server->sampleRate();
    channels = device->format().channels;
  }

  // One block; what the left speaker played, by mix frame.
  void pump() {
    const int64_t first = server->mixFrame();
    device->pump(kBlock);
    for (int f = 0; f < kBlock; ++f)
      played.emplace_back(first + f,
                          device->buffer()[static_cast<size_t>(f) * channels]);
  }

  // The first mix frame anything was heard on, or -1.
  int64_t firstHeard() const {
    for (const auto &[frame, value] : played)
      if (value != 0.0f)
        return frame;
    return -1;
  }

  PhAudioServer *server = nullptr;
  PhNullAudioDevice *device = nullptr;
  int rate = 0;
  int channels = 0;
  std::vector<std::pair<int64_t, float>> played;
};

// The mix clock is what has been rendered: it moves by the block, and reads
// smoothly inside the last one.
TEST_F(PhPlaybackSyncTest, TheMixClockCountsWhatWasRendered) {
  const int64_t before = server->mixFrame();
  device->pump(kBlock);
  device->pump(kBlock);
  EXPECT_EQ(server->mixFrame(), before + 2 * kBlock);
  const double now = server->mixTime();
  EXPECT_GE(now, static_cast<double>(before + kBlock) / rate);
  EXPECT_LE(now, static_cast<double>(before + 2 * kBlock) / rate);
}

// Two clips told in different blocks, given one frame, are heard from that
// frame -- not from the block either was told in.
TEST_F(PhPlaybackSyncTest, TwoClipsToldInDifferentBlocksStartOnOneSample) {
  PhAudioPlayer a, b;
  a.setClip(rampClip(rate));
  b.setClip(rampClip(rate));
  a.open();
  b.open();

  // Not on a block boundary, so a start rounded to a block would show.
  const int64_t start = server->mixFrame() + 3 * kBlock + 100;
  const double at = static_cast<double>(start) / rate;
  a.playAt(at, 0.0);
  pump();
  b.playAt(at, 0.0);
  while (server->mixFrame() < start + 4 * kBlock)
    pump();

  EXPECT_EQ(firstHeard(), start);
  for (const auto &[frame, value] : played) {
    const float expected =
        frame < start ? 0.0f : 2.0f * rampAt(frame - start, rate);
    ASSERT_FLOAT_EQ(value, expected) << "at mix frame " << frame;
  }
}

// Told after its moment has passed, a clip starts where it would have been by
// now: it has lost its beginning, but it is on the same sample as the clip
// that was told in time.
TEST_F(PhPlaybackSyncTest, AClipToldLateIsWhereItWouldHaveBeen) {
  PhAudioPlayer onTime, late;
  onTime.setClip(rampClip(rate));
  late.setClip(rampClip(rate));
  onTime.open();
  late.open();

  const int64_t start = server->mixFrame() + 100;
  const double at = static_cast<double>(start) / rate;
  onTime.playAt(at, 0.0);
  pump();
  pump();
  late.playAt(at, 0.0);
  played.clear();
  pump();
  pump();

  for (const auto &[frame, value] : played)
    ASSERT_FLOAT_EQ(value, 2.0f * rampAt(frame - start, rate))
        << "at mix frame " << frame;
}

// A start given a later position plays from there.
TEST_F(PhPlaybackSyncTest, AClipStartsFromThePositionItIsGiven) {
  PhAudioPlayer player;
  player.setClip(rampClip(rate));
  player.open();

  const int64_t start = server->mixFrame() + kBlock + 10;
  player.playAt(static_cast<double>(start) / rate, 0.5);
  pump();
  pump();
  pump();
  EXPECT_EQ(firstHeard(), start);
  for (const auto &[frame, value] : played)
    if (frame >= start)
      ASSERT_NEAR(value, rampAt(rate / 2 + (frame - start), rate), 1e-6f);
}

// The whole path: a timeline in a 2D scene conducting two placed audio
// players. Each player would start on its own at scene start; the timeline
// takes them over and starts both on one sample of the mix clock.
TEST_F(PhPlaybackSyncTest, ATimelineStartsItsClipsOnOneSample) {
  PhScene2d scene;
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Audio);
  for (const char *name : {"A", "B"}) {
    PhNode2d *node = scene.createNode(name);
    auto player = std::make_shared<PhAudioPlayerComponent2d>();
    player->setClip(rampClip(rate));
    node->addComponent(player);
    PhTimelineClip clip;
    clip.reference = node->getId();
    track.clips.push_back(clip);
  }
  auto timelineComponent = std::make_shared<PhTimelineComponent2d>();
  PhTimelineComponent2d *conductor = timelineComponent.get();
  conductor->setTimeline(timeline);
  scene.createNode("Timeline")->addComponent(timelineComponent);

  scene.load();
  scene.start();
  for (int i = 0; i < 40; ++i) {
    scene.update(1.0 / 60.0);
    pump();
  }

  const int64_t start = firstHeard();
  ASSERT_GE(start, 0) << "the timeline started its players";
  EXPECT_TRUE(conductor->playing());
  for (const auto &[frame, value] : played)
    if (frame >= start)
      ASSERT_FLOAT_EQ(value, 2.0f * rampAt(frame - start, rate))
          << "both on the same sample, at mix frame " << frame;

  scene.stop();
  scene.unload();
}

// A trigger in a graph starts a timeline in another scene: the command is
// carried to that scene's thread, and the timeline starts its players on one
// sample. Until then the timeline holds its players, though each would start
// on its own when the scene does.
TEST_F(PhPlaybackSyncTest, AGraphTransportStartsATimelineInAnotherScene) {
  auto show = std::make_shared<PhScene2d>();
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Audio);
  for (const char *name : {"A", "B"}) {
    PhNode2d *node = show->createNode(name);
    auto player = std::make_shared<PhAudioPlayerComponent2d>();
    player->setClip(rampClip(rate));
    node->addComponent(player);
    PhTimelineClip clip;
    clip.reference = node->getId();
    track.clips.push_back(clip);
  }
  auto conductor = std::make_shared<PhTimelineComponent2d>();
  conductor->setTimeline(timeline);
  conductor->setAutoPlay(false);
  PhNode2d *timelineNode = show->createNode("Timeline");
  timelineNode->addComponent(conductor);

  auto *scenes = PhEngine::getInstance().getSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  ASSERT_TRUE(scenes->registerScene("sync-show", show));
  auto runtime = scenes->getRuntimeForSceneId(show->getId());
  ASSERT_TRUE(runtime);
  runtime->load();
  runtime->start();

  PhGraphScene graph;
  auto *transport = static_cast<PhTransportNode *>(
      graph.addNode(std::make_shared<PhTransportNode>()));
  transport->setTargetId(timelineNode->getId());

  for (int i = 0; i < 10; ++i) {
    transport->process();
    runtime->update();
    pump();
  }
  EXPECT_EQ(firstHeard(), -1) << "held until the trigger";

  transport->findInput("play")->setValue(PhVariant(uint64_t{1}));
  for (int i = 0; i < 40; ++i) {
    transport->process();
    runtime->update();
    pump();
  }
  const int64_t start = firstHeard();
  ASSERT_GE(start, 0) << "the trigger started the timeline";
  for (const auto &[frame, value] : played)
    if (frame >= start)
      ASSERT_FLOAT_EQ(value, 2.0f * rampAt(frame - start, rate))
          << "both on the same sample, at mix frame " << frame;
  EXPECT_TRUE(transport->findOutput("playing")->value().toBool())
      << "and the graph hears back that it plays";

  runtime->stop();
  runtime->unload();
  scenes->unregisterScene("sync-show");
}

// The Trigger button on a Manual Trigger node plays a sound in the graph:
// the button runs the node, and its pulse runs whatever is wired to it. And
// again after the graph is stopped and started, when the pulse count -- the
// value on the wire -- starts over from the one the player last saw.
TEST_F(PhPlaybackSyncTest, AManualTriggerPlaysAnAudioPlayerNode) {
  PhGraphScene graph;
  auto *trigger = static_cast<PhManualTriggerNode *>(
      graph.addNode(std::make_shared<PhManualTriggerNode>()));
  auto *player = static_cast<PhAudioPlayerNode *>(
      graph.addNode(std::make_shared<PhAudioPlayerNode>()));
  player->setClip(rampClip(rate));
  ASSERT_NE(graph.connect(trigger->findOutput("trigger"),
                          player->findInput("restart")),
            nullptr);

  for (int run = 0; run < 2; ++run) {
    graph.load();
    graph.start();
    graph.update(1.0 / 60.0);
    played.clear();
    pump();
    EXPECT_EQ(firstHeard(), -1) << "waits for its trigger, run " << run;

    graph.processNode(trigger); // what the Trigger button does
    played.clear();
    pump();
    EXPECT_EQ(firstHeard(), played.front().first)
        << "plays from the next block, run " << run;
    EXPECT_TRUE(player->findOutput("playing")->value().toBool());

    graph.stop();
    graph.unload();
  }
}

// A movie anchored to the mix clock: from the frame it was given, it sounds
// the media time it was given -- after a seek, whose sound need not start
// where the seek said it landed. Needs ffmpeg to make the movie and a decoder
// for it.
TEST_F(PhPlaybackSyncTest, AMovieIsHeardFromItsMomentAtItsPosition) {
  const auto dir = std::filesystem::temp_directory_path() / "PhPlaybackSync";
  std::filesystem::create_directories(dir);
  const auto path = (dir / "ramp.mkv").string();
  // The sound is its own clock: every sample holds a quarter of its time.
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i color=c=gray:s=64x64:r=30:d=3 "
      "-f lavfi -i \"aevalsrc=0.25*t|0.25*t:s=" +
      std::to_string(rate) + ":d=3\" -c:v mjpeg -c:a pcm_f32le -shortest \"" +
      path + "\"";
  if (std::system(make.c_str()) != 0)
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";

  PhMediaPlayer movie;
  movie.setSourcePath(path);
  if (!movie.open() || !movie.hasAudio())
    GTEST_SKIP() << "no decoder for the test movie";

  constexpr double kFrom = 1.0;
  movie.cue(kFrom);
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!movie.isCued() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_TRUE(movie.isCued());
  EXPECT_NEAR(movie.position(), kFrom, 1e-9) << "held at the target";

  const int64_t start = server->mixFrame() + kBlock + 37;
  movie.playAt(static_cast<double>(start) / rate, kFrom);
  while (server->mixFrame() < start + 8 * kBlock)
    pump();

  // Nothing before its moment. The sound itself may begin a little after it:
  // a seek lands where the picture can start, and the stream's first sound
  // there can be a few milliseconds on -- that gap stays silent.
  const int64_t heard = firstHeard();
  EXPECT_GE(heard, start);
  EXPECT_LE(heard, start + rate / 200);
  // Whatever is heard is what belongs at that moment, to within the 1ms a
  // Matroska timestamp is written to.
  for (const auto &[frame, value] : played)
    if (frame >= heard)
      ASSERT_NEAR(value,
                  0.25 * (kFrom + static_cast<double>(frame - start) / rate),
                  0.25 * 0.001)
          << "the sound at mix frame " << frame << " is from the wrong time";

  // The picture follows the same clock. Read once the clock has stopped
  // moving through the last block, so both readings see the same time.
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_NEAR(movie.position(),
              kFrom + server->mixTime() - static_cast<double>(start) / rate,
              1e-9);
  movie.close();
}
