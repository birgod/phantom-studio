#include <PhEngine.hpp>
#include <animation/PhLottie.hpp>
#include <animation/PhLottiePlayback.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <resource/vector/PhLottieResource.hpp>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
constexpr int kBlock = 480;

// Two seconds of nothing, at 30 frames a second.
const std::string kFile = R"({"v":"5.7.0","fr":30,"ip":0,"op":60,"w":320,)"
                          R"("h":200,"layers":[{"ty":4,"nm":"a","ip":0,)"
                          R"("op":60,"st":0,"sr":1,"ks":{},"shapes":[]}]})";
// Shows the picture p.png in the folder images.
const std::string kWithPicture =
    R"({"v":"5.7.0","fr":30,"ip":0,"op":60,"w":320,"h":200,"assets":[)"
    R"({"id":"p","w":16,"h":16,"u":"images/","p":"p.png","e":0}],)"
    R"("layers":[{"ty":2,"refId":"p","nm":"a","ip":0,"op":60,"st":0,"sr":1,)"
    R"("ks":{}}]})";

class PhLottiePlaybackTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }
  void SetUp() override {
    auto lottie = std::make_shared<PhLottie>();
    ASSERT_TRUE(lottie->load(kFile));
    playback.setAnimation(std::move(lottie));
  }
  PhLottiePlayback playback;
};

} // namespace

TEST_F(PhLottiePlaybackTest, GoesRoundOrStaysOnItsEnd) {
  EXPECT_DOUBLE_EQ(playback.duration(), 2.0);
  playback.advance(1.0);
  EXPECT_DOUBLE_EQ(playback.position(), 0.0); // nobody told it to play
  playback.play();
  playback.advance(0.5);
  EXPECT_FLOAT_EQ(playback.frame(), 15.0f);
  playback.advance(2.0);
  EXPECT_NEAR(playback.position(), 0.5, 1e-9);
  EXPECT_TRUE(playback.isLive());
  playback.setLoop(false);
  playback.advance(5.0);
  EXPECT_EQ(playback.playbackState(), PhPlaybackState::Ended);
  EXPECT_FLOAT_EQ(playback.frame(), 60.0f);
  EXPECT_FALSE(playback.isLive());
  playback.play();
  EXPECT_DOUBLE_EQ(playback.position(), 0.0);
}

TEST_F(PhLottiePlaybackTest, GoesBackwardsToo) {
  playback.setLoop(false);
  playback.setRate(-2.0);
  playback.play();
  EXPECT_DOUBLE_EQ(playback.position(), 2.0);
  playback.advance(0.0);
  EXPECT_TRUE(playback.isPlaying());
  playback.advance(0.25);
  EXPECT_NEAR(playback.position(), 1.5, 1e-9);
  playback.advance(1.0);
  EXPECT_EQ(playback.playbackState(), PhPlaybackState::Ended);
  EXPECT_DOUBLE_EQ(playback.position(), 0.0);
  playback.setLoop(true);
  playback.play();
  playback.advance(1.25);
  EXPECT_NEAR(playback.position(), 1.5, 1e-9);
}

TEST_F(PhLottiePlaybackTest, AMomentAskedForIsShown) {
  playback.seek(1.0);
  EXPECT_EQ(playback.playbackState(), PhPlaybackState::Paused);
  EXPECT_FLOAT_EQ(playback.frame(), 30.0f);
  playback.seek(100.0);
  EXPECT_DOUBLE_EQ(playback.position(), 2.0);
  playback.stop();
  EXPECT_FLOAT_EQ(playback.frame(), 0.0f);
}

// As a timeline starts it: ahead of time, and with the sound.
TEST_F(PhLottiePlaybackTest, StartsOnAMomentOfTheMix) {
  auto *server = PhEngine::instance().findSubsystem<PhAudioServer>();
  ASSERT_NE(server, nullptr);
  server->registerBackend(std::make_shared<PhNullAudioBackend>());
  server->setOutputDeviceId(
      PhAudioServer::makeDeviceId(PhNullAudioBackend::kName));
  auto *device = static_cast<PhNullAudioDevice *>(server->outputDevice());
  ASSERT_NE(device, nullptr);
  const double rate = server->sampleRate();
  const auto pass = [&](double seconds) {
    for (int left = static_cast<int>(seconds * rate); left > 0; left -= kBlock)
      device->pump(kBlock);
  };
  pass(0.1);
  const double block = kBlock / rate;
  const double from = server->mixTime();
  playback.cue(0.5);
  playback.playAt(from + 0.2, 0.5);
  EXPECT_TRUE(playback.isPlaying());
  pass(0.1);
  playback.advance(0.1);
  EXPECT_DOUBLE_EQ(playback.position(), 0.5); // not yet
  pass(0.3);
  // However much passed for the owner.
  playback.advance(7.0);
  EXPECT_NEAR(playback.position(), 0.5 + server->mixTime() - from - 0.2, block);

  // Told of its next start, it goes on until then.
  const double now = server->mixTime();
  const double was = playback.position();
  playback.playAt(now + 0.2, 0.0);
  pass(0.1);
  playback.advance(0.0);
  EXPECT_NEAR(playback.position(), was + 0.1, 2 * block);
  pass(0.2);
  playback.advance(0.0);
  EXPECT_NEAR(playback.position(), 0.1, 2 * block);

  // Told late, it is where it would be.
  playback.pause();
  playback.playAt(server->mixTime() - 0.3, 0.0);
  playback.advance(0.0);
  EXPECT_NEAR(playback.position(), 0.3, block);
}

TEST_F(PhLottiePlaybackTest, AFileIsReadForAnyNumberOfPlayers) {
  const fs::path folder = fs::temp_directory_path() / "PhLottiePlaybackTest";
  fs::create_directories(folder);
  const fs::path path = folder / "a.json";
  std::ofstream(path) << kFile;
  EXPECT_TRUE(PhLottieResource::claimsFile(path.string()));

  PhLottieResource resource;
  resource.loadSource(path.string());
  resource.load();
  EXPECT_EQ(resource.status().severity, PhSeverity::Ok)
      << resource.status().message;
  EXPECT_FLOAT_EQ(resource.size().x(), 320.0f);
  EXPECT_FLOAT_EQ(resource.frameRate(), 30.0f);
  EXPECT_DOUBLE_EQ(resource.duration(), 2.0);
  const auto file = resource.file();
  ASSERT_NE(file, nullptr);
  const auto one = file->open(), other = file->open();
  ASSERT_TRUE(one && other);
  EXPECT_NE(one, other);

  // What was taken of one that is read again stays.
  std::ofstream(path) << kWithPicture;
  resource.reload();
  EXPECT_NE(resource.file(), file);
  EXPECT_TRUE(one->isLoaded());
  EXPECT_EQ(resource.status().severity, PhSeverity::Warning);
  EXPECT_NE(resource.status().message.find("p.png"), std::string::npos)
      << resource.status().message;

  std::ofstream(path) << R"({"layers": 3, "w": 1, "h": 1, "op": 1})";
  EXPECT_FALSE(PhLottieResource::claimsFile(path.string()));
  resource.reload();
  EXPECT_EQ(resource.file(), nullptr);
  EXPECT_EQ(resource.status().severity, PhSeverity::Error);
  std::error_code ignored;
  fs::remove_all(folder, ignored);
}
