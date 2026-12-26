// Starting together: players given one moment of the mix clock come out on
// one sample -- whichever block they were told in, and however late.
//
// The mixer is pulled through a null device by hand, so the test decides when
// time passes and reads the speakers sample by sample.

#include <PhEngine.hpp>
#include <animation/PhTimelinePlayer.hpp>
#include <audio/PhAudioClip.hpp>
#include <audio/PhAudioPlayer.hpp>
#include <audio/PhMusicalClock.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhAudioSource.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <core/PhImage.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/nodes/audio/PhAudioPlayerNode.hpp>
#include <graph/nodes/flow/PhManualTriggerNode.hpp>
#include <media/PhMediaPlayer.hpp>
#include <resource/audio/PhAudioClipResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <resource/texture/PhMediaTextureResource.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhAudioPlayerLayerComponent.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhTransportNode.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kBlock = 256;

// What a ramp clip holds at frame i: never 0, so its first frame is heard.
float rampAt(int64_t i, int sampleRate) {
  return static_cast<float>(i + 1) / static_cast<float>(sampleRate);
}

// A one-second mono clip whose every sample says where in the clip it is.
// Whatever comes out says what was playing when.
PhRef<PhAudioClipResource> rampClip(int sampleRate) {
  auto pcm = std::make_shared<std::vector<float>>(sampleRate);
  for (int i = 0; i < sampleRate; ++i)
    (*pcm)[i] = rampAt(i, sampleRate);
  auto resource = std::make_shared<PhAudioClipResource>();
  resource->setClip(
      std::make_shared<PhAudioClip>(std::move(pcm), 1, sampleRate));
  return PhRef<PhAudioClipResource>(resource);
}

// Where a movie of this test alone is made: another that runs beside it would
// write the same one anew while it is played.
std::filesystem::path moviePath(const std::string &name) {
  const auto dir =
      std::filesystem::temp_directory_path() / "PhPlaybackSync" /
      testing::UnitTest::GetInstance()->current_test_info()->name();
  std::filesystem::create_directories(dir);
  return dir / name;
}

// Three seconds of grey whose every sample of sound holds a quarter of its
// time. Empty without ffmpeg to make it.
std::string rampMovie(int sampleRate, const std::string &name = "ramp.mkv") {
  const std::string path = moviePath(name).string();
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i color=c=gray:s=64x64:r=30:d=3 "
      "-f lavfi -i \"aevalsrc=0.25*t|0.25*t:s=" +
      std::to_string(sampleRate) +
      ":d=3\" -c:v mjpeg -c:a pcm_f32le -shortest \"" + path + "\"";
  return std::system(make.c_str()) == 0 ? path : std::string();
}

// Three seconds of grey with a tone of 440 Hz.
std::string toneMovie(int sampleRate, const std::string &name) {
  const std::string path = moviePath(name).string();
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i color=c=gray:s=64x64:r=30:d=3 "
      "-f lavfi -i \"aevalsrc=0.4*sin(2*PI*440*t)|0.4*sin(2*PI*440*t):s=" +
      std::to_string(sampleRate) +
      ":d=3\" -c:v mjpeg -c:a pcm_f32le -shortest \"" + path + "\"";
  return std::system(make.c_str()) == 0 ? path : std::string();
}

// Three seconds of moving pictures without a sound.
std::string silentMovie(const std::string &name) {
  const std::string path = moviePath(name).string();
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i testsrc=s=64x64:r=30:d=3 -an "
      "-pix_fmt yuvj420p -c:v mjpeg \"" +
      path + "\"";
  return std::system(make.c_str()) == 0 ? path : std::string();
}

template <typename Done> bool waitFor(Done &&done) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!done() && std::chrono::steady_clock::now() < end)
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  return done();
}

} // namespace

class PhPlaybackSyncTest : public ::testing::Test {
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
  }

  // One block; what the left speaker played, by mix frame.
  void pump() {
    const int64_t first = server->mixFrame();
    device->pump(kBlock);
    for (int f = 0; f < kBlock; ++f)
      played.emplace_back(first + f,
                          device->buffer()[static_cast<size_t>(f) * channels]);
  }

  // The same at the speakers' pace, which leaves a decoder the time it has.
  void pumpInTime() {
    pump();
    std::this_thread::sleep_for(
        std::chrono::microseconds(1'000'000 * kBlock / rate));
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

// What keeps with a clock elsewhere is moved a few samples: the sound goes on
// from there, with nothing left out but those.
TEST_F(PhPlaybackSyncTest, ANudgedClipGoesOnAFewSamplesFurther) {
  PhAudioPlayer player;
  player.setClip(rampClip(rate));
  player.open();
  player.playAt(static_cast<double>(server->mixFrame()) / rate, 0.0);
  pump();
  pump();
  player.nudge(5.0 / rate);
  pump();
  pump();
  ASSERT_EQ(played.size(), 4u * kBlock);
  int moved = 0;
  for (size_t i = 1; i < played.size(); ++i) {
    const double by = (played[i].second - played[i - 1].second) * rate;
    if (by < 1.5)
      continue;
    ++moved;
    EXPECT_NEAR(by, 6.0, 0.05);
    EXPECT_EQ(i, 2u * kBlock);
  }
  EXPECT_EQ(moved, 1);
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
  PhSceneComposite scene;
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Audio);
  for (const char *name : {"A", "B"}) {
    PhLayer *node = scene.createLayer(name);
    auto player = std::make_shared<PhAudioPlayerLayerComponent>();
    player->setClip(rampClip(rate));
    node->addComponent(player);
    PhTimelineClip clip;
    clip.reference = node->id();
    track.clips.push_back(clip);
  }
  auto timelineComponent = std::make_shared<PhTimelineLayerComponent>();
  PhTimelineLayerComponent *conductor = timelineComponent.get();
  conductor->setTimeline(timeline);
  scene.createLayer("Timeline")->addComponent(timelineComponent);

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

// The end of a clip on a timeline is on its sample too, whatever the frames.
TEST_F(PhPlaybackSyncTest, ATimelineEndsItsClipsOnTheirSample) {
  PhSceneComposite scene;
  PhLayer *node = scene.createLayer("A");
  auto player = std::make_shared<PhAudioPlayerLayerComponent>();
  player->setClip(rampClip(rate));
  player->setPlayOnStart(false);
  node->addComponent(player);
  PhTimeline timeline;
  PhTimelineClip clip;
  clip.reference = node->id();
  clip.duration = 0.3;
  timeline.addTrack(PhTimelineTrackKind::Audio).clips.push_back(clip);
  timeline.setDuration(0.8);
  auto conductor = std::make_shared<PhTimelineLayerComponent>();
  conductor->setTimeline(timeline);
  scene.createLayer("Timeline")->addComponent(conductor);
  scene.load();
  scene.start();
  for (int i = 0; i < 40; ++i) {
    scene.update(1.0 / 60.0);
    for (int b = 0; b < 3; ++b)
      pump();
  }
  const int64_t start = firstHeard();
  ASSERT_GE(start, 0);
  const int64_t end = start + std::llround(0.3 * rate);
  for (const auto &[frame, value] : played)
    if (frame >= start && frame < end - 1)
      ASSERT_FLOAT_EQ(value, rampAt(frame - start, rate)) << frame - end;
    else if (frame >= end + rate / 100)
      ASSERT_EQ(value, 0.0f) << frame - end;
  EXPECT_NEAR(player->transport()->position(), 0.3, 2.0 / rate);
  scene.stop();
  scene.unload();
}

// A player that turns up while the timeline plays -- a node added, a movie
// that opens on its first frame -- joins where its clip has got to, on the
// same sample as the ones that were there from the start.
TEST_F(PhPlaybackSyncTest, APlayerThatTurnsUpLateJoinsInStep) {
  PhSceneComposite scene;
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Audio);
  PhLayer *early = scene.createLayer("Early");
  auto earlyPlayer = std::make_shared<PhAudioPlayerLayerComponent>();
  earlyPlayer->setClip(rampClip(rate));
  earlyPlayer->setPlayOnStart(false);
  early->addComponent(earlyPlayer);
  for (const std::string reference : {early->id(), std::string("late")}) {
    PhTimelineClip clip;
    clip.reference = reference;
    track.clips.push_back(clip);
  }
  auto conductor = std::make_shared<PhTimelineLayerComponent>();
  conductor->setTimeline(timeline);
  scene.createLayer("Timeline")->addComponent(conductor);

  scene.load();
  scene.start();
  for (int i = 0; i < 30; ++i) {
    scene.update(1.0 / 60.0);
    pump();
  }
  ASSERT_TRUE(conductor->playing());

  PhLayer *late = scene.createLayer("Late");
  late->setId("late");
  auto latePlayer = std::make_shared<PhAudioPlayerLayerComponent>();
  latePlayer->setClip(rampClip(rate));
  latePlayer->setPlayOnStart(false);
  late->addComponent(latePlayer);
  late->loadNode();
  scene.update(1.0 / 60.0);
  played.clear();
  pump();
  pump();

  // Both sounding, and at one place in the clip.
  EXPECT_TRUE(latePlayer->isPlaying());
  EXPECT_NEAR(latePlayer->transport()->position(),
              earlyPlayer->transport()->position(), 0.5 / rate);
  for (size_t i = 1; i < played.size(); ++i)
    ASSERT_NEAR(played[i].second - played[i - 1].second, 2.0f / rate, 1e-7f)
        << "both ramps at mix frame " << played[i].first;

  scene.stop();
  scene.unload();
}

// A trigger in a graph starts a timeline in another scene: the command is
// carried to that scene's thread, and the timeline starts its players on one
// sample. Until then the timeline holds its players, though each would start
// on its own when the scene does.
TEST_F(PhPlaybackSyncTest, AGraphTransportStartsATimelineInAnotherScene) {
  auto show = std::make_shared<PhSceneComposite>();
  PhTimeline timeline;
  auto &track = timeline.addTrack(PhTimelineTrackKind::Audio);
  for (const char *name : {"A", "B"}) {
    PhLayer *node = show->createLayer(name);
    auto player = std::make_shared<PhAudioPlayerLayerComponent>();
    player->setClip(rampClip(rate));
    node->addComponent(player);
    PhTimelineClip clip;
    clip.reference = node->id();
    track.clips.push_back(clip);
  }
  auto conductor = std::make_shared<PhTimelineLayerComponent>();
  conductor->setTimeline(timeline);
  conductor->setAutoPlay(false);
  PhLayer *timelineNode = show->createLayer("Timeline");
  timelineNode->addComponent(conductor);

  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  ASSERT_TRUE(scenes->registerScene("sync-show", show));
  auto runtime = scenes->findRuntimeForSceneId(show->id());
  ASSERT_TRUE(runtime);
  runtime->load();
  runtime->start();

  PhGraphScene graph;
  auto *transport = static_cast<PhTransportNode *>(
      graph.graph().addNode(std::make_shared<PhTransportNode>()));
  transport->setTargetId(timelineNode->id());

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
      graph.graph().addNode(std::make_shared<PhManualTriggerNode>()));
  auto *player = static_cast<PhAudioPlayerNode *>(
      graph.graph().addNode(std::make_shared<PhAudioPlayerNode>()));
  player->setClip(rampClip(rate));
  ASSERT_NE(graph.graph().connect(trigger->findOutput("fired"),
                                  player->findInput("restart")),
            nullptr);

  for (int run = 0; run < 2; ++run) {
    graph.load();
    graph.start();
    graph.update(1.0 / 60.0);
    played.clear();
    pump();
    EXPECT_EQ(firstHeard(), -1) << "waits for its trigger, run " << run;

    graph.graph().processNode(trigger); // what the Trigger button does
    // It starts on the step's moment, a little ahead, on the mix clock.
    const int64_t start = std::llround(graph.graph().startMoment() * rate);
    played.clear();
    while (server->mixFrame() < start + kBlock)
      pump();
    EXPECT_EQ(firstHeard(), start) << "run " << run;
    EXPECT_TRUE(player->findOutput("playing")->value().toBool());

    graph.stop();
    graph.unload();
  }
}

// A cued movie shows the picture it was cued to: before it ever plays (a
// timeline holding it at its start), and after it played somewhere else (a
// timeline stopped and sent back to 0). An H.264 file, as the demos use.
TEST_F(PhPlaybackSyncTest, ACuedMovieShowsThePictureItWasCuedTo) {
  const auto dir = std::filesystem::temp_directory_path() / "PhPlaybackSync";
  std::filesystem::create_directories(dir);
  const auto path = (dir / "cue.mp4").string();
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i testsrc2=s=160x90:r=30:d=4 "
      "-f lavfi -i \"sine=f=440:r=" +
      std::to_string(rate) +
      ":d=4\" -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest \"" + path +
      "\"";
  if (std::system(make.c_str()) != 0)
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";

  PhMediaPlayer movie;
  movie.setSourcePath(path);
  if (!movie.open())
    GTEST_SKIP() << "no decoder for the test movie";

  auto pictureAfterCue = [&](double position) {
    movie.cue(position);
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    PhVideoFrame frame;
    while (std::chrono::steady_clock::now() < deadline) {
      frame = movie.acquireFrame();
      if (movie.isCued() && frame.isValid() &&
          std::abs(frame.ptsSec - position) < 0.5)
        break;
      std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return frame;
  };

  PhVideoFrame first = pictureAfterCue(0.0);
  ASSERT_TRUE(first.isValid()) << "a picture before it ever plays";
  EXPECT_NEAR(first.ptsSec, 0.0, 1.0 / 30.0);

  // Played on to two seconds, then sent back.
  movie.playAt(server->mixTime() + 0.01, 0.0);
  while (server->mixFrame() < 2 * rate) {
    pump();
    movie.acquireFrame();
  }
  PhVideoFrame back = pictureAfterCue(0.5);
  ASSERT_TRUE(back.isValid());
  EXPECT_NEAR(back.ptsSec, 0.5, 1.0 / 30.0)
      << "not the picture it was showing when it stopped";
  movie.close();
}

// A movie that is over shows what it is sent to, stands there, and goes on from
// there -- as a sound does.
TEST_F(PhPlaybackSyncTest, AMovieThatIsOverGoesOnFromWhereItIsSent) {
  const std::string path = silentMovie("silent.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  PhMediaPlayer movie;
  movie.setSourcePath(path);
  if (!movie.open())
    GTEST_SKIP() << "no decoder for the test movie";
  movie.seek(2.8);
  movie.play();
  ASSERT_TRUE(
      waitFor([&] { return movie.playbackState() == PhPlaybackState::Ended; }));

  movie.seek(1.0);
  EXPECT_EQ(movie.playbackState(), PhPlaybackState::Paused);
  EXPECT_NEAR(movie.position(), 1.0, 1e-9);
  ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
  EXPECT_NEAR(movie.acquireFrame().ptsSec, 1.0, 1.0 / 30.0);
  EXPECT_NEAR(movie.position(), 1.0, 1e-9);

  movie.play();
  ASSERT_TRUE(waitFor([&] { return movie.position() > 1.1; }));
  EXPECT_LT(movie.position(), 2.8) << "not from where it was";
  EXPECT_GT(movie.acquireFrame().ptsSec, 1.0);
}

// Sent elsewhere while it is on its way, a movie is not ready before it is
// there: whoever waits for it would start without it.
TEST_F(PhPlaybackSyncTest, AMovieSentElsewhereOnItsWayIsReadyOnlyThere) {
  const std::string path = silentMovie("silent.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  PhMediaPlayer movie;
  movie.setSourcePath(path);
  if (!movie.open())
    GTEST_SKIP() << "no decoder for the test movie";
  using Clock = std::chrono::steady_clock;
  const auto spin = [](Clock::duration time) {
    for (const auto end = Clock::now() + time; Clock::now() < end;)
      std::this_thread::yield();
  };
  // How long it takes to get somewhere.
  Clock::duration way{};
  constexpr int kMeasured = 5;
  for (int i = 0; i < kMeasured; ++i) {
    const auto start = Clock::now();
    movie.cue(i % 2 ? 0.5 : 2.5);
    ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
    way += (Clock::now() - start) / kMeasured;
  }
  constexpr int kTimes = 60;
  int early = 0;
  for (int i = 0; i < kTimes; ++i) {
    movie.cue(2.5);
    spin(way * i / kTimes);
    movie.cue(0.5);
    const auto end = Clock::now() + std::chrono::seconds(5);
    while (!movie.isCued() && Clock::now() < end)
      std::this_thread::yield();
    ASSERT_TRUE(movie.isCued());
    // Ready once, it stays so: nothing was taken from it.
    bool isEarly = false;
    for (const auto until = Clock::now() + way; Clock::now() < until;)
      isEarly |= !movie.isCued();
    early += isEarly;
    EXPECT_NEAR(movie.acquireFrame().ptsSec, 0.5, 1.0 / 30.0);
  }
  EXPECT_EQ(early, 0);
}

// An MP4 made the ordinary way (libx264 with B-frames, AAC) starts each stream
// past its own beginning and says so in an edit list: the picture two frames
// on, the sound past the encoder's priming. Both have to come out on the clock
// the file means, or the picture is behind the sound by the difference.
TEST_F(PhPlaybackSyncTest, AnMp4sPictureAndSoundAreOnOneClock) {
  const auto dir = std::filesystem::temp_directory_path() / "PhPlaybackSync";
  std::filesystem::create_directories(dir);
  const auto path = (dir / "stamped.mp4").string();
  // Every picture's brightness says which it is (16 + 2 per frame in video
  // range, 30 fps); the sound is silent until exactly 2s, then a tone.
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i "
      "\"nullsrc=s=64x64:r=30:d=4,geq=lum='16+N*2':cb=128:cr=128\" "
      "-f lavfi -i \"aevalsrc='gte(t\\,2)*0.5*sin(2*PI*1000*t)':s=" +
      std::to_string(rate) +
      ":d=4\" -c:v libx264 -pix_fmt yuv420p -c:a aac -shortest \"" + path +
      "\"";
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

  const int64_t start = server->mixFrame() + kBlock;
  movie.playAt(static_cast<double>(start) / rate, kFrom);
  int checked = 0;
  // At the speakers' pace: a decoder is not asked to keep up with a mix
  // pulled faster than it plays.
  while (server->mixFrame() < start + int64_t(rate) * 3 / 2) {
    pump();
    std::this_thread::sleep_for(
        std::chrono::microseconds(1'000'000 * kBlock / rate));
    const PhVideoFrame frame = movie.acquireFrame();
    if (!frame.isValid() || !frame.image ||
        frame.image->format() != PhPixelFormat::RGBA8)
      continue;
    // The picture stamped with a time is the picture of that time.
    // Video range stretched to full: 2 steps of luma are 2 * 255 / 219 of red.
    const double index = frame.image->data()[0] / (2.0 * 255.0 / 219.0);
    const double shown = index / 30.0;
    ASSERT_NEAR(shown, frame.ptsSec, 1.5 / 30.0)
        << "picture " << shown << "s is stamped " << frame.ptsSec << "s";
    ++checked;
  }
  EXPECT_GT(checked, 10);

  // The tone starts at media 2s, which plays one second after the start.
  const int64_t expected = start + int64_t(rate) * (2.0 - kFrom);
  int64_t heard = -1;
  for (const auto &[frame, value] : played)
    if (frame >= start && std::abs(value) > 0.05f) {
      heard = frame;
      break;
    }
  ASSERT_GE(heard, 0) << "the tone was heard";
  EXPECT_NEAR(static_cast<double>(heard - expected) / rate, 0.0, 0.005)
      << "the sound is on the file's clock";
  movie.close();
}

// A looping movie goes back to its first picture when its clock comes round,
// and keeps to the clock from there. The decoder reaches the end first, by as
// much as it reads ahead: the next lap's pictures are what comes after the last
// ones, not pictures from long ago to be thrown away.
TEST_F(PhPlaybackSyncTest, ALoopingMovieComesRoundToItsFirstPicture) {
  const auto dir = std::filesystem::temp_directory_path() / "PhPlaybackSync";
  std::filesystem::create_directories(dir);
  const auto path = (dir / "loop.mp4").string();
  // Every picture's brightness says which it is, as above. No B-frames, so the
  // picture starts at 0 with no edit list to apply.
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i "
      "\"nullsrc=s=64x64:r=30:d=2,geq=lum='16+N*2':cb=128:cr=128\" "
      "-f lavfi -i \"sine=f=440:r=" +
      std::to_string(rate) +
      ":d=2\" -c:v libx264 -bf 0 -pix_fmt yuv420p -c:a aac -shortest \"" +
      path + "\"";
  if (std::system(make.c_str()) != 0)
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";

  PhMediaPlayer movie;
  movie.setSourcePath(path);
  movie.setLoop(true);
  if (!movie.open())
    GTEST_SKIP() << "no decoder for the test movie";
  const double length = movie.duration();
  ASSERT_GT(length, 1.5);

  movie.cue(0.0);
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (!movie.isCued() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  ASSERT_TRUE(movie.isCued());

  const int64_t start = server->mixFrame() + kBlock;
  movie.playAt(static_cast<double>(start) / rate, 0.0);
  int checkedAfterWrap = 0;
  // At the speakers' pace, on past the end into the second lap.
  while (server->mixFrame() <
         start + static_cast<int64_t>(rate * (length + 1.0))) {
    pump();
    std::this_thread::sleep_for(
        std::chrono::microseconds(1'000'000 * kBlock / rate));
    const double clock = movie.position();
    const PhVideoFrame frame = movie.acquireFrame();
    const double elapsed =
        static_cast<double>(server->mixFrame() - start) / rate;
    if (elapsed < length + 0.2 || !frame.isValid() || !frame.image ||
        frame.image->format() != PhPixelFormat::RGBA8)
      continue;
    EXPECT_LT(clock, 1.5) << "the position comes round with the clock";
    const double shown = frame.image->data()[0] / (2.0 * 255.0 / 219.0) / 30.0;
    ASSERT_NEAR(shown, clock, 3.0 / 30.0)
        << "showing " << shown << "s when the movie is at " << clock << "s";
    ++checkedAfterWrap;
  }
  EXPECT_GT(checkedAfterWrap, 10);
  movie.close();
}

// One pulse in a graph starts everything wired to it on one sample: two audio
// players of the graph's own and a movie on a media texture -- the texture of
// a material on a 3D object, a resource in no scene.
TEST_F(PhPlaybackSyncTest, OnePulseStartsAClipAndAMediaTextureTogether) {
  const auto dir = std::filesystem::temp_directory_path() / "PhPlaybackSync";
  std::filesystem::create_directories(dir);
  const auto path = (dir / "texture.mp4").string();
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i testsrc2=s=160x90:r=30:d=4 "
      "-c:v libx264 -pix_fmt yuv420p \"" +
      path + "\"";
  if (std::system(make.c_str()) != 0)
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";

  auto movie = std::make_shared<PhMovieResource>();
  movie->setSourcePath(path);
  auto texture = std::make_shared<PhMediaTextureResource>();
  texture->setSource(std::static_pointer_cast<PhResource>(movie));
  texture->enable();
  texture->update(); // what drawing it does: opens the movie
  ASSERT_NE(texture->transport(), nullptr) << "a texture in use has a playhead";

  PhGraphScene graph;
  auto *trigger = static_cast<PhManualTriggerNode *>(
      graph.graph().addNode(std::make_shared<PhManualTriggerNode>()));
  PhAudioPlayerNode *players[2];
  for (auto *&player : players) {
    player = static_cast<PhAudioPlayerNode *>(
        graph.graph().addNode(std::make_shared<PhAudioPlayerNode>()));
    player->setClip(rampClip(rate));
    ASSERT_NE(graph.graph().connect(trigger->findOutput("fired"),
                                    player->findInput("play")),
              nullptr);
  }
  auto *video = static_cast<PhTransportNode *>(
      graph.graph().addNode(std::make_shared<PhTransportNode>()));
  video->setTargetId(texture->id());
  ASSERT_NE(graph.graph().connect(trigger->findOutput("fired"),
                                  video->findInput("play")),
            nullptr);
  graph.load();
  graph.start();

  EXPECT_TRUE(trigger->trigger("fired")); // as a remote tool would
  const double moment = graph.graph().startMoment();
  const int64_t start = std::llround(moment * rate);
  while (server->mixFrame() < start + 4 * kBlock) {
    pump();
    texture->update();
  }

  EXPECT_EQ(firstHeard(), start);
  for (const auto &[frame, value] : played)
    if (frame >= start)
      ASSERT_FLOAT_EQ(value, 2.0f * rampAt(frame - start, rate))
          << "both clips on one sample, at mix frame " << frame;
  // The movie is on the same clock: where it is is how long since the moment.
  EXPECT_EQ(texture->transport()->playbackState(), PhPlaybackState::Playing);
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_NEAR(texture->transport()->position(), server->mixTime() - moment,
              1e-9);

  graph.stop();
  graph.unload();
  texture->disable();
}

// A movie anchored to the mix clock: from the frame it was given, it sounds
// the media time it was given -- after a seek, whose sound need not start
// where the seek said it landed. Needs ffmpeg to make the movie and a decoder
// for it.
TEST_F(PhPlaybackSyncTest, AMovieIsHeardFromItsMomentAtItsPosition) {
  // The sound is its own clock.
  const std::string path = rampMovie(rate);
  if (path.empty())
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

// Paused at a moment to come, a clip is heard up to that sample and stands
// there; what is left of it is gone within a few milliseconds.
TEST_F(PhPlaybackSyncTest, AClipIsPausedOnTheSampleItIsTold) {
  PhAudioPlayer player;
  player.setClip(rampClip(rate));
  player.open();
  EXPECT_FALSE(player.pauseAt(server->mixTime() + 1.0)) << "it does not play";
  const int64_t start = server->mixFrame();
  player.playAt(static_cast<double>(start) / rate, 0.25);
  pump();
  const int64_t until = start + 5 * kBlock + 77;
  ASSERT_TRUE(player.pauseAt(static_cast<double>(until) / rate));
  while (server->mixFrame() < until + rate / 50)
    pump();
  for (const auto &[frame, value] : played) {
    if (frame < until)
      ASSERT_NEAR(value, rampAt(rate / 4 + frame - start, rate), 1e-6f)
          << "at mix frame " << frame;
    else if (frame >= until + rate / 100)
      ASSERT_EQ(value, 0.0f) << "at mix frame " << frame;
  }
  for (size_t i = 1; i < played.size(); ++i)
    ASSERT_LT(std::abs(played[i].second - played[i - 1].second), 0.3f / 48)
        << "no click at mix frame " << played[i].first;
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Paused);
  EXPECT_NEAR(player.position(),
              0.25 + static_cast<double>(until - start) / rate, 0.5 / rate);

  // Told to play meanwhile, it is not paused.
  player.play();
  ASSERT_TRUE(player.pauseAt(server->mixTime() + 0.02));
  player.play();
  while (server->mixFrame() < until + rate / 10)
    pump();
  EXPECT_TRUE(player.isPlaying());
}

// Started again at a moment to come, it goes on until then.
TEST_F(PhPlaybackSyncTest, AClipThatStartsAgainGoesOnUntilThen) {
  PhAudioPlayer player;
  player.setClip(rampClip(rate));
  player.open();
  const int64_t start = server->mixFrame();
  player.playAt(static_cast<double>(start) / rate, 0.0);
  pump();
  const int64_t again = start + 4 * kBlock + 33;
  player.playAt(static_cast<double>(again) / rate, 0.5);
  while (server->mixFrame() < again + rate / 20)
    pump();
  for (const auto &[frame, value] : played) {
    if (frame < again)
      ASSERT_NEAR(value, rampAt(frame - start, rate), 1e-6f) << frame - again;
    else if (frame >= again + rate / 100)
      ASSERT_NEAR(value, rampAt(rate / 2 + frame - again, rate), 1e-6f)
          << frame - again;
  }
}

// A one-second tone, its pitch to be told by how often it crosses zero.
PhRef<PhAudioClipResource> toneClip(int sampleRate, double hertz) {
  auto pcm = std::make_shared<std::vector<float>>(sampleRate);
  for (int i = 0; i < sampleRate; ++i)
    (*pcm)[static_cast<size_t>(i)] = static_cast<float>(
        0.5 * std::sin(2.0 * std::numbers::pi * hertz * i / sampleRate));
  auto resource = std::make_shared<PhAudioClipResource>();
  resource->setClip(
      std::make_shared<PhAudioClip>(std::move(pcm), 1, sampleRate));
  return PhRef<PhAudioClipResource>(resource);
}
double hertzOf(const std::vector<std::pair<int64_t, float>> &played,
               int64_t from, int64_t to, int sampleRate) {
  int crossings = 0;
  float before = 0.0f;
  for (const auto &[frame, value] : played) {
    if (frame > from && frame < to && before < 0.0f && value >= 0.0f)
      ++crossings;
    before = value;
  }
  return static_cast<double>(crossings) * sampleRate /
         static_cast<double>(to - from);
}

// Told how fast, a clip is where that makes it, at the pitch it was recorded
// at, or higher by as much as it is faster.
TEST_F(PhPlaybackSyncTest, AClipGoesAsFastAsItIsTold) {
  for (const bool keepPitch : {true, false}) {
    played.clear();
    PhAudioPlayer player;
    player.setClip(toneClip(rate, 440.0));
    player.setKeepPitch(keepPitch);
    player.setRate(1.5);
    player.open();
    const int64_t start = server->mixFrame() + 100;
    player.playAt(static_cast<double>(start) / rate, 0.0);
    while (server->mixFrame() < start + rate / 2)
      pump();
    EXPECT_NEAR(player.position(),
                1.5 * static_cast<double>(server->mixFrame() - start) / rate,
                1e-6);
    EXPECT_NEAR(
        hertzOf(played, start + rate / 20, start + rate / 20 + rate / 4, rate),
        keepPitch ? 440.0 : 660.0, 8.0);
    // It is over sooner.
    while (server->mixFrame() < start + rate * 3 / 4)
      pump();
    EXPECT_EQ(player.playbackState(), PhPlaybackState::Ended);
  }
}

// As fast as the music, from the sample its tempo changes on, and wherever that
// has it.
TEST_F(PhPlaybackSyncTest, AClipGoesWithTheTempoOfTheMusic) {
  PhMusicalClock &music = server->music();
  music.setTempo(120.0);
  PhAudioPlayer player;
  player.setClip(rampClip(rate));
  player.setKeepPitch(false);
  player.setTempo(120.0);
  player.open();
  const int64_t start = server->mixFrame();
  player.playAt(static_cast<double>(start) / rate, 0.0);
  while (server->mixFrame() < start + 20 * kBlock)
    pump();
  const int64_t faster = server->mixFrame();
  music.setTempo(150.0);
  while (server->mixFrame() < faster + 20 * kBlock)
    pump();
  EXPECT_NEAR(player.speed(), 1.25, 1e-9);
  for (const auto &[frame, value] : played)
    if (frame >= start && frame < faster + 20 * kBlock)
      ASSERT_NEAR(value,
                  rampAt(0, rate) +
                      static_cast<double>(frame < faster
                                              ? frame - start
                                              : faster - start +
                                                    (frame - faster) * 1.25) /
                          rate,
                  1e-5)
          << frame - faster;
  music.setTempo(120.0);
}

// Told where to be while the device thread is in the middle of a block, that
// is where it is once the block is over.
TEST_F(PhPlaybackSyncTest, AClipIsWhereItWasPutWhileABlockWasRead) {
  PhAudioPlayer player;
  player.setAutoRegister(false); // read here, by a thread of its own
  player.setClip(rampClip(rate));
  player.setLoop(true);
  player.open();
  std::atomic<bool> running{true};
  std::atomic<int> blocks{0};
  std::thread device([&] {
    std::vector<float> out(kBlock * 2);
    while (running) {
      player.voice()->read(out.data(), kBlock, 2);
      ++blocks;
    }
  });
  const auto waitForBlocks = [&](int count) {
    for (const int end = blocks + count; blocks < end;)
      std::this_thread::yield();
  };
  int cues = 0, stops = 0;
  for (int i = 0; i < 200; ++i) {
    player.seek(0.8);
    player.play();
    waitForBlocks(2);
    player.cue(0.25);
    waitForBlocks(2);
    cues += std::abs(player.position() - 0.25) < 1.0 / rate;
    player.play();
    waitForBlocks(2);
    player.stop();
    waitForBlocks(2);
    stops += player.playbackState() == PhPlaybackState::Stopped;
  }
  running = false;
  device.join();
  EXPECT_EQ(cues, 200);
  EXPECT_EQ(stops, 200);
}

// Told to stop at the very moment it was to start, it does not play, and told
// to start again it does: whatever was said last is what it does.
TEST_F(PhPlaybackSyncTest, AClipToldOtherwiseAsItStartsDoesThat) {
  PhAudioPlayer player;
  player.setAutoRegister(false); // read here, by a thread of its own
  player.setClip(rampClip(rate));
  player.open();
  std::atomic<bool> running{true};
  std::atomic<int> blocks{0};
  std::thread device([&] {
    std::vector<float> out(kBlock * 2);
    while (running) {
      player.voice()->read(out.data(), kBlock, 2);
      ++blocks;
    }
  });
  // The mix clock stands, so this is a frame of every block.
  const double moment =
      static_cast<double>(server->mixFrame() + kBlock / 2) / rate;
  // Told to start there, and otherwise a little after that.
  const auto startsAnd = [&](int after, const auto &tell) {
    player.stop();
    player.playAt(moment, 0.25);
    // Volatile, or there would be no waiting at all.
    for (volatile int wait = after % 1000; wait > 0;)
      wait = wait - 1;
    tell();
    for (const int end = blocks + 2; blocks < end;)
      std::this_thread::yield();
  };
  // Often, but not for long where the two threads get little time.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(2);
  int times = 0, stops = 0, cues = 0, starts = 0, pauses = 0;
  for (; times < 20'000 && std::chrono::steady_clock::now() < deadline;
       ++times) {
    startsAnd(times, [&] { player.stop(); });
    stops += player.playbackState() == PhPlaybackState::Stopped;

    startsAnd(times, [&] { player.cue(0.5); });
    cues += player.playbackState() == PhPlaybackState::Paused &&
            std::abs(player.position() - 0.5) < 1.0 / rate;

    startsAnd(times, [&] { player.playAt(moment, 0.5); });
    starts += player.position() >= 0.5;

    // One that is to play can be told when to pause, at any moment until it is
    // over.
    startsAnd(times, [&] {
      pauses += player.pauseAt(moment + 1.0) ||
                player.playbackState() == PhPlaybackState::Ended;
    });
  }
  running = false;
  device.join();
  EXPECT_EQ(stops, times);
  EXPECT_EQ(cues, times);
  EXPECT_EQ(starts, times);
  EXPECT_EQ(pauses, times);
}

// Round a part of it: what is before that is heard once, and it is the sample
// after the last that is the first again.
TEST_F(PhPlaybackSyncTest, AClipGoesRoundAPartOfIt) {
  PhAudioPlayer player;
  player.setClip(rampClip(rate));
  player.setLoop(true);
  player.setLoopRange(0.05, 0.15);
  player.open();
  const int64_t start = server->mixFrame() + 10;
  player.playAt(static_cast<double>(start) / rate, 0.0);
  while (server->mixFrame() < start + rate * 2 / 5)
    pump();
  const int first = rate / 20, lap = rate / 10;
  for (const auto &[frame, value] : played) {
    if (frame < start)
      continue;
    const int64_t at = frame - start;
    ASSERT_NEAR(value,
                rampAt(at < first ? at : first + (at - first) % lap, rate),
                1e-6f)
        << at;
  }
  // Not looping, it ends where the part does.
  player.setLoop(false);
  while (server->mixFrame() < start + rate * 3 / 5)
    pump();
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Ended);
  EXPECT_NEAR(player.position(), 0.15, 1.0 / rate);
  EXPECT_NEAR(player.range().start, 0.05, 1.0 / rate);
  EXPECT_NEAR(player.duration(), 1.0, 1.0 / rate);
}

// At another speed a movie's sound is the one of the picture at every moment,
// also as the speed changes.
TEST_F(PhPlaybackSyncTest, AMovieGoesAsFastAsItIsTold) {
  const std::string path = rampMovie(rate, "ramp.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  for (const double speed : {0.5, 1.5, 2.0}) {
    PhMediaPlayer movie;
    movie.setSourcePath(path);
    movie.setKeepPitch(false);
    movie.setRate(speed);
    if (!movie.open() || !movie.hasAudio())
      GTEST_SKIP() << "no decoder for the test movie";
    movie.cue(0.5);
    ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
    played.clear();
    const int64_t start = server->mixFrame() + 100;
    movie.playAt(static_cast<double>(start) / rate, 0.5);
    while (server->mixFrame() < start + rate / 4)
      pumpInTime();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_NEAR(movie.position(),
                0.5 + speed * static_cast<double>(server->mixFrame() - start) /
                          rate,
                1e-6);
    const int64_t turned = server->mixFrame();
    const double there =
        0.5 + speed * static_cast<double>(turned - start) / rate;
    movie.setRate(1.0);
    while (server->mixFrame() < turned + rate / 4)
      pumpInTime();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_NEAR(movie.position(),
                there + static_cast<double>(server->mixFrame() - turned) / rate,
                1e-6);
    for (const auto &[frame, value] : played) {
      if (frame < start) {
        ASSERT_EQ(value, 0.0f);
        continue;
      }
      // Nothing from before the seek is there to read between.
      if (frame < start + 3)
        continue;
      const double at =
          frame < turned
              ? 0.5 + speed * static_cast<double>(frame - start) / rate
              : there + static_cast<double>(frame - turned) / rate;
      ASSERT_NEAR(value, 0.25 * at, 1e-4)
          << "at " << speed << ", mix frame " << frame - turned;
    }
  }
}

// play() and a change of speed while it plays by itself, at the pitch it was
// recorded at.
TEST_F(PhPlaybackSyncTest, AMovieThatPlaysByItselfChangesItsSpeed) {
  const std::string path = toneMovie(rate, "tone.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  PhMediaPlayer movie;
  movie.setSourcePath(path);
  if (!movie.open() || !movie.hasAudio())
    GTEST_SKIP() << "no decoder for the test movie";
  ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
  movie.play();
  for (int i = 0; i < 20; ++i)
    pumpInTime();
  const double before = movie.position();
  EXPECT_NEAR(before, 20.0 * kBlock / rate, 2.0 * kBlock / rate);
  const int64_t faster = server->mixFrame();
  movie.setRate(2.0);
  while (server->mixFrame() < faster + rate / 2)
    pumpInTime();
  std::this_thread::sleep_for(std::chrono::milliseconds(20));
  EXPECT_NEAR(movie.position(),
              20.0 * kBlock / rate +
                  2.0 * static_cast<double>(server->mixFrame() - faster) / rate,
              1e-3);
  EXPECT_NEAR(hertzOf(played, faster + rate / 10, faster + rate / 2, rate),
              440.0, 8.0);
  for (size_t i = 1; i < played.size(); ++i)
    ASSERT_LT(std::abs(played[i].second - played[i - 1].second), 0.06f)
        << "no click at mix frame " << played[i].first - faster;

  // Paused, and on from there at that speed.
  movie.pause();
  const double held = movie.position();
  pumpInTime();
  EXPECT_EQ(movie.position(), held);
  movie.play();
  ASSERT_TRUE(waitFor([&] {
    pumpInTime();
    return movie.position() > held + 0.1;
  }));
  // And somewhere else.
  movie.seek(0.25);
  ASSERT_TRUE(waitFor([&] { return movie.position() < 0.3; }));
  ASSERT_TRUE(waitFor([&] {
    pumpInTime();
    return movie.position() > 0.5;
  }));
  EXPECT_LT(movie.position(), 0.6);
}

// With the music, whatever its tempo does, and paused where it then is.
TEST_F(PhPlaybackSyncTest, AMovieGoesWithTheTempoOfTheMusic) {
  const std::string path = rampMovie(rate, "ramp.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  PhMusicalClock &music = server->music();
  music.setTempo(100.0);
  PhMediaPlayer movie;
  movie.setSourcePath(path);
  movie.setKeepPitch(false);
  movie.setTempo(100.0);
  if (!movie.open() || !movie.hasAudio())
    GTEST_SKIP() << "no decoder for the test movie";
  movie.cue(0.25);
  ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
  const int64_t start = server->mixFrame() + 100;
  movie.playAt(static_cast<double>(start) / rate, 0.25);
  const double counted = music.counted(static_cast<double>(start) / rate);
  const auto placeAt = [&] {
    return 0.25 + (music.counted(server->mixTime()) - counted) * 60.0 / 100.0;
  };
  for (const double tempo : {100.0, 130.0, 90.0, 180.0}) {
    music.setTempo(tempo);
    for (int i = 0; i < 20; ++i)
      pumpInTime();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    EXPECT_NEAR(movie.position(), placeAt(), 1e-6) << tempo;
    EXPECT_NEAR(movie.speed(), tempo / 100.0, 1e-9);
    // What is heard at the end of the block is where the picture is.
    EXPECT_NEAR(played.back().second, 0.25 * movie.position(), 2e-4) << tempo;
  }
  const double until =
      static_cast<double>(server->mixFrame() + rate / 5) / rate;
  ASSERT_TRUE(movie.pauseAt(until));
  music.setTempo(120.0);
  const double there = 0.25 + (music.counted(until) - counted) * 60.0 / 100.0;
  while (server->mixTime() < until + 0.02)
    pumpInTime();
  ASSERT_TRUE(waitFor(
      [&] { return movie.playbackState() == PhPlaybackState::Paused; }));
  EXPECT_NEAR(movie.position(), there, 1e-6);
  music.setTempo(120.0);
}

// Round a part of a movie: sound and picture come round together, and what is
// before it is played once.
TEST_F(PhPlaybackSyncTest, AMovieGoesRoundAPartOfIt) {
  const std::string path = rampMovie(rate, "ramp.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  for (const double speed : {1.0, 1.5}) {
    PhMediaPlayer movie;
    movie.setSourcePath(path);
    movie.setKeepPitch(false);
    movie.setLoop(true);
    movie.setLoopRange(0.51, 1.013);
    movie.setRate(speed);
    if (!movie.open() || !movie.hasAudio())
      GTEST_SKIP() << "no decoder for the test movie";
    EXPECT_NEAR(movie.range().start, 0.51, 1e-9);
    EXPECT_NEAR(movie.range().end, 1.013, 1e-9);
    movie.cue(0.3);
    ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
    played.clear();
    const int64_t start = server->mixFrame() + 100;
    movie.playAt(static_cast<double>(start) / rate, 0.3);
    const auto placeAt = [&](double elapsed) {
      const double at = 0.3 + elapsed * speed;
      return at < 1.013 ? at : 0.51 + std::fmod(at - 0.51, 0.503);
    };
    int pictures = 0;
    while (server->mixFrame() < start + 2 * rate) {
      pumpInTime();
      const double before = movie.position();
      const PhVideoFrame frame = movie.acquireFrame();
      if (server->mixFrame() < start + rate || !frame.isValid() ||
          before > 1.0 || before < 0.52)
        continue;
      // The last picture at or before the clock.
      EXPECT_LE(frame.ptsSec, movie.position() + 1e-3);
      EXPECT_NEAR(frame.ptsSec, before, 2.0 / 30.0);
      ++pictures;
    }
    EXPECT_GT(pictures, 50);
    for (const auto &[frame, value] : played) {
      if (frame < start)
        continue;
      const double at = placeAt(static_cast<double>(frame - start) / rate);
      // Between two samples across the seam it is neither.
      if (std::abs(at - 0.51) < 3.0 * speed / rate ||
          std::abs(at - 1.013) < 3.0 * speed / rate)
        continue;
      ASSERT_NEAR(value, 0.25 * at, 2e-4)
          << "at " << speed << ", " << frame - start;
    }
    // Another part, while it plays.
    movie.setLoopRange(1.5, 1.8);
    ASSERT_TRUE(waitFor([&] {
      pumpInTime();
      return movie.position() >= 1.5;
    }));
    for (int i = 0; i < 200; ++i) {
      pumpInTime();
      ASSERT_GE(movie.position(), 1.5 - 1e-6);
      ASSERT_LE(movie.position(), 1.8 + 1e-6);
    }
  }
}

// A movie is over when it has been heard to its end, not when it is decoded.
TEST_F(PhPlaybackSyncTest, AMovieIsOverWhenItHasBeenHeard) {
  const std::string path = rampMovie(rate, "ramp.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  PhMediaPlayer movie;
  movie.setSourcePath(path);
  movie.setLoopRange(0.0, 2.5); // it ends there, not looping
  if (!movie.open() || !movie.hasAudio())
    GTEST_SKIP() << "no decoder for the test movie";
  movie.cue(2.0);
  ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
  const int64_t start = server->mixFrame() + 100;
  movie.playAt(static_cast<double>(start) / rate, 2.0);
  while (server->mixFrame() < start + rate * 2 / 5)
    pumpInTime();
  EXPECT_TRUE(movie.isPlaying()) << "a tenth of a second is still to come";
  ASSERT_TRUE(waitFor([&] {
    pumpInTime();
    return movie.playbackState() == PhPlaybackState::Ended;
  }));
  EXPECT_NEAR(movie.position(), 2.5, 1e-6);
  float last = 0.0f;
  for (const auto &[frame, value] : played)
    last = std::max(last, value);
  EXPECT_NEAR(last, 0.25 * 2.5, 1e-3);
  // From the beginning again.
  movie.play();
  ASSERT_TRUE(waitFor([&] { return movie.position() < 1.0; }));
  ASSERT_TRUE(waitFor([&] {
    pumpInTime();
    return movie.isPlaying() && movie.position() > 0.05;
  }));
  EXPECT_LT(movie.position(), 1.0);
}

// A clip whose front is cut off begins that far into what it plays, wherever
// the timeline is started.
TEST_F(PhPlaybackSyncTest, ATimelineClipBeginsWhereItsFrontIsCut) {
  for (const double from : {0.0, 0.1}) {
    played.clear();
    PhAudioPlayer player;
    player.setClip(rampClip(rate));
    player.open();
    PhTimeline timeline;
    PhTimelineClip clip;
    clip.reference = "sound";
    clip.start = 0.05;
    clip.duration = 0.4;
    clip.from = 0.2;
    timeline.addTrack(PhTimelineTrackKind::Audio).clips.push_back(clip);
    PhTimelinePlayer conductor;
    conductor.setClock([this] { return server->mixTime(); });
    conductor.setTransport("sound", &player);
    conductor.setTimeline(timeline);
    const int64_t start = server->mixFrame() + rate / 10;
    conductor.playAt(static_cast<double>(start) / rate, from);
    while (server->mixFrame() < start + rate / 5) {
      conductor.evaluate(nullptr);
      pump();
    }
    const int64_t begins =
        start + std::max<int64_t>(0, std::llround((0.05 - from) * rate));
    const int64_t first =
        std::llround((0.2 + std::max(0.0, from - 0.05)) * rate);
    EXPECT_NEAR(static_cast<double>(firstHeard()), static_cast<double>(begins),
                1.0);
    for (const auto &[frame, value] : played)
      if (frame > begins)
        ASSERT_NEAR(value, rampAt(first + frame - begins, rate), 2.0f / rate)
            << frame - begins;
    conductor.stop();
  }
}

// With the music, a timeline is where the music it is arranged to would be.
TEST_F(PhPlaybackSyncTest, ATimelineGoesWithTheTempoOfTheMusic) {
  PhMusicalClock &music = server->music();
  music.setTempo(120.0);
  PhTimeline timeline;
  timeline.setTempo(120.0);
  timeline.setDuration(100.0);
  PhTimelinePlayer conductor;
  conductor.setClock([this] { return server->mixTime(); });
  conductor.setMusicCount([&](double time) { return music.counted(time); });
  conductor.setTimeline(timeline);
  conductor.play();
  conductor.evaluate(nullptr);
  const double begun =
      music.counted(server->mixTime()) - conductor.time() * 2.0;
  for (const double tempo : {120.0, 180.0, 60.0, 133.0}) {
    music.setTempo(tempo);
    for (int i = 0; i < 30; ++i) {
      pump();
      if (i % 3 == 0)
        conductor.evaluate(nullptr);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    conductor.evaluate(nullptr);
    EXPECT_NEAR(conductor.time(),
                (music.counted(server->mixTime()) - begun) / 2.0, 1e-4)
        << tempo;
    EXPECT_NEAR(conductor.speed(), tempo / 120.0, 1e-9);
    EXPECT_EQ(conductor.rate(), 1.0);
  }
  conductor.setMusicCount(nullptr);
  conductor.evaluate(nullptr);
  EXPECT_EQ(conductor.speed(), 1.0);
  music.setTempo(120.0);
}

// A movie paused at a moment to come: its sound ends there, its picture and
// its position stand there, and it goes on from there.
TEST_F(PhPlaybackSyncTest, AMovieIsPausedAtTheMomentItIsTold) {
  const std::string path = rampMovie(rate, "ramp.mov");
  if (path.empty())
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  PhMediaPlayer movie;
  movie.setSourcePath(path);
  if (!movie.open() || !movie.hasAudio())
    GTEST_SKIP() << "no decoder for the test movie";
  const auto waitFor = [](auto &&done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done() && std::chrono::steady_clock::now() < end)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    return done();
  };
  movie.cue(1.0);
  ASSERT_TRUE(waitFor([&] { return movie.isCued(); }));
  const int64_t start = server->mixFrame() + 100;
  movie.playAt(static_cast<double>(start) / rate, 1.0);
  pump();
  pump();
  const int64_t until = start + 8 * kBlock + 51;
  ASSERT_TRUE(movie.pauseAt(static_cast<double>(until) / rate));
  EXPECT_TRUE(movie.isPlaying());
  while (server->mixFrame() < until + 4 * kBlock)
    pump();
  const double there = 1.0 + static_cast<double>(until - start) / rate;
  EXPECT_NEAR(movie.position(), there, 1e-6);
  ASSERT_TRUE(waitFor(
      [&] { return movie.playbackState() == PhPlaybackState::Paused; }));
  EXPECT_NEAR(movie.position(), there, 1e-6);
  int64_t last = -1;
  for (const auto &[frame, value] : played)
    if (value != 0.0f)
      last = frame;
  EXPECT_LT(last, until);
  EXPECT_GE(last, until - 2);

  played.clear();
  movie.play();
  pump();
  EXPECT_NEAR(played.front().second, 0.25 * there, 0.25 * 0.002);
  movie.close();
}

// A player with a Quantize: a pulse waits for the line of the music, and what
// it asks for happens on the line's sample.
TEST_F(PhPlaybackSyncTest, AGraphPlaysRestartsAndStopsOnTheBeat) {
  PhGraphScene scene;
  auto *player = static_cast<PhAudioPlayerNode *>(
      scene.graph().addNode(std::make_shared<PhAudioPlayerNode>()));
  player->setClip(rampClip(rate));
  player->setQuantize("1/4");
  PhMusicalClock &music = server->music();
  music.setTempo(120.0);
  scene.load();
  scene.start();
  const auto step = [&] {
    scene.update(1.0 / 60.0);
    for (int i = 0; i < 3; ++i)
      pump();
  };
  const auto pulse = [&](const char *pin) {
    PhGraphPort *port = player->findInput(pin);
    port->setValue(port->revision() + 1);
    step();
  };
  const auto waiting = [&] {
    return player->findOutput("waiting")->value().toBool();
  };
  const auto lineAt = [&](double quarter) {
    return std::llround(*music.momentOf(quarter) * rate);
  };
  const auto goTo = [&](int64_t frame) {
    while (server->mixFrame() < frame)
      step();
  };
  // Standing, there is nothing to wait for.
  pulse("restart");
  EXPECT_FALSE(waiting());
  EXPECT_TRUE(player->transport()->isPlaying());
  player->transport()->stop();

  music.playAt(0.0, static_cast<double>(server->mixFrame()) / rate);
  goTo(lineAt(0.2));
  played.clear();
  pulse("play");
  EXPECT_TRUE(waiting());
  const int64_t first = lineAt(1.0);
  goTo(lineAt(1.3));
  EXPECT_FALSE(waiting());
  EXPECT_EQ(firstHeard(), first);

  pulse("restart");
  const int64_t second = lineAt(2.0);
  goTo(lineAt(2.3));
  pulse("stop");
  EXPECT_TRUE(player->transport()->isPlaying());
  const int64_t third = lineAt(3.0);
  goTo(lineAt(3.3));
  EXPECT_FALSE(player->transport()->isPlaying());
  EXPECT_EQ(player->transport()->position(), 0.0);
  for (const auto &[frame, value] : played) {
    const auto by = frame < second ? first : second;
    if (frame >= third + rate / 100)
      ASSERT_EQ(value, 0.0f) << frame - third;
    else if (frame >= first && frame < third &&
             (frame < second || frame >= second + rate / 100))
      ASSERT_NEAR(value, rampAt(frame - by, rate), 1e-6f) << frame - by;
  }

  // The last one asked for is the one that happens.
  pulse("play");
  pulse("stop");
  goTo(lineAt(4.3));
  EXPECT_FALSE(player->transport()->isPlaying());
  scene.stop();
  scene.unload();
  music.stop();
  music.seek(0.0);
}

// A clip still decoding when the player is told to start: the start waits for
// the samples, and once they come it is where it would have been had they been
// there all along -- on the same sample as everything given that moment.
TEST_F(PhPlaybackSyncTest, AClipThatArrivesLateIsWhereItWouldHaveBeen) {
  auto resource = std::make_shared<PhAudioClipResource>();
  PhAudioPlayer player;
  player.setClip(PhRef<PhAudioClipResource>(resource));
  player.open();

  const int64_t start = server->mixFrame() + 100;
  player.playAt(static_cast<double>(start) / rate, 0.0);
  pump();
  pump();
  EXPECT_EQ(firstHeard(), -1);

  resource->setClip(rampClip(rate)->clip());
  played.clear();
  pump();
  ASSERT_FALSE(played.empty());
  for (const auto &[frame, value] : played)
    ASSERT_FLOAT_EQ(value, rampAt(frame - start, rate))
        << "at mix frame " << frame;
}

// A clip replaced while it plays (a reload, a new file) is heard from the same
// place on, without a stop or a restart.
TEST_F(PhPlaybackSyncTest, AReplacedClipPlaysOnFromWhereItWas) {
  auto resource = std::make_shared<PhAudioClipResource>();
  resource->setClip(rampClip(rate)->clip());
  PhAudioPlayer player;
  player.setClip(PhRef<PhAudioClipResource>(resource));
  player.open();
  player.play();
  pump();
  pump();
  const double before = player.position();
  EXPECT_GT(before, 0.0);

  auto louder = std::make_shared<std::vector<float>>(rate, 0.5f);
  resource->setClip(std::make_shared<PhAudioClip>(louder, 1, rate));
  played.clear();
  pump();
  EXPECT_EQ(player.playbackState(), PhPlaybackState::Playing);
  EXPECT_GE(player.position(), before);
  for (const auto &[frame, value] : played)
    ASSERT_FLOAT_EQ(value, 0.5f) << "at mix frame " << frame;
}
