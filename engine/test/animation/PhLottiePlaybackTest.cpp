#include <PhEngine.hpp>
#include <animation/PhLottie.hpp>
#include <animation/PhLottiePlayback.hpp>
#include <audio/device/PhAudioServer.hpp>
#include <audio/device/PhNullAudioBackend.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <core/PhImage.hpp>
#include <resource/vector/PhLottieResource.hpp>

#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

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

// Its frames are 10 to 70, two seconds. "loop" is the second half of a second
// from 0.5 on; "in" and "out" are moments; one lies past the end.
const std::string kWithMarkers =
    R"({"v":"5.7.0","fr":30,"ip":10,"op":70,"w":320,"h":200,"markers":[)"
    R"({"tm":55,"cm":"out","dr":0},{"tm":25,"cm":"loop\n","dr":15},)"
    R"({"tm":10,"cm":"in","dr":0},{"tm":10,"cm":"","dr":5},)"
    R"({"tm":500,"cm":"never","dr":5},{"tm":30,"cm":"in","dr":5}],)"
    R"("layers":[{"ty":4,"nm":"a","ip":0,"op":90,"st":0,"sr":1,"ks":{},)"
    R"("shapes":[]}]})";

// Every kind of value left open: of "title" the file has more than the text.
const std::string kWithSlots =
    R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,)"
    R"("fonts":{"list":[{"fName":"F","fFamily":"Arial","fStyle":"Regular"}]},)"
    R"("slots":{"title":{"p":{"k":[{"s":{"s":20,"f":"F","t":"a } b\rc",)"
    R"("j":0,"tr":0,"lh":24,"fc":[0,0,0]},"t":0}]}},)"
    R"("nobody":{"p":{"a":0,"k":1}},)"
    R"("fill":{"p":{"a":1,"k":[{"t":0,"s":[0.25,0.5,1]},)"
    R"({"t":60,"s":[1,1,1]}]}}},)"
    R"("layers":[{"ty":4,"nm":"a","ip":0,"op":60,"st":0,"sr":1,"ks":{)"
    R"("o":{"a":0,"k":40,"sid":"fade"}},"shapes":[{"ty":"gr","it":[)"
    R"({"ty":"rc","p":{"a":0,"k":[50,50]},"s":{"a":0,"k":[60,40],)"
    R"("sid":"box"},"r":{"a":0,"k":[5],"sid":"round"}},)"
    R"({"ty":"fl","c":{"sid":"fill"},"o":{"a":0,"k":100}},)"
    R"({"ty":"tr"}]}]},)"
    R"({"ty":5,"nm":"t","ip":0,"op":60,"st":0,"sr":1,"ks":{},)"
    R"("t":{"d":{"sid":"title"},"p":{},"m":{"g":1},"a":[]}}]})";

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

// As a state machine has it played.
TEST_F(PhLottiePlaybackTest, CountsItsRounds) {
  const auto expectPlayed = [&](int rounds, bool isOver) {
    const auto played = playback.takePlayed();
    EXPECT_EQ(played.rounds, rounds);
    EXPECT_EQ(played.isOver, isOver);
  };
  for (const double rate : {1.0, -1.0}) {
    playback.take({.rate = rate, .rounds = 3}, true);
    const auto way = [&] {
      return rate < 0.0 ? 2.0 - playback.position() : playback.position();
    };
    EXPECT_DOUBLE_EQ(way(), 0.0);
    playback.advance(0.0);
    EXPECT_DOUBLE_EQ(way(), 0.0);
    playback.advance(1.5);
    expectPlayed(0, false);
    playback.advance(1.0);
    EXPECT_NEAR(way(), 0.5, 1e-9);
    expectPlayed(1, false);
    playback.advance(100.0);
    EXPECT_DOUBLE_EQ(way(), 2.0);
    EXPECT_EQ(playback.playbackState(), PhPlaybackState::Ended);
    expectPlayed(2, true);

    playback.take({.rate = rate, .rounds = 2, .isBouncing = true}, true);
    playback.advance(1.5);
    EXPECT_NEAR(way(), 1.5, 1e-9);
    playback.advance(1.0);
    EXPECT_NEAR(way(), 1.5, 1e-9);
    playback.advance(1.0);
    EXPECT_NEAR(way(), 0.5, 1e-9);
    expectPlayed(0, false);
    playback.advance(1.0);
    EXPECT_NEAR(way(), 0.5, 1e-9);
    expectPlayed(1, false);
    playback.advance(3.6);
    EXPECT_DOUBLE_EQ(way(), 0.0);
    EXPECT_FALSE(playback.isPlaying());
    expectPlayed(1, true);

    playback.take({.rate = rate, .isLooping = false, .isBouncing = true}, true);
    playback.advance(4.5);
    expectPlayed(0, true);
  }
  playback.take({.isLooping = false}, true);
  playback.advance(3.0);
  expectPlayed(0, true);
  expectPlayed(0, false);
}

TEST_F(PhLottiePlaybackTest, AnotherCourseGoesOnFromWhereItIs) {
  using Part = PhLottiePlayback::Part;
  playback.take({.isLooping = false}, true);
  playback.advance(0.75);
  playback.take({.rate = -1.0, .isLooping = false});
  EXPECT_NEAR(playback.position(), 0.75, 1e-9);
  playback.advance(1.0);
  EXPECT_EQ(playback.playbackState(), PhPlaybackState::Ended);
  // At its end already, it begins again; held, it stays there.
  playback.take({.rate = -1.0, .isPlaying = false});
  EXPECT_DOUBLE_EQ(playback.position(), 0.0);
  playback.take({.rate = -1.0});
  EXPECT_DOUBLE_EQ(playback.position(), 2.0);
  // The moment is the animation's, whatever part of it that is in.
  playback.seekFrame(45.0);
  playback.take({.part = Part{1.0, 1.0}});
  EXPECT_NEAR(playback.position(), 0.5, 1e-9);
  EXPECT_FLOAT_EQ(playback.frame(), 45.0f);
  playback.take({.part = Part{0.0, 1.0}});
  EXPECT_DOUBLE_EQ(playback.position(), 0.0);
  playback.take({.part = Part{1.0, 1.0}, .rate = -1.0});
  EXPECT_DOUBLE_EQ(playback.position(), 1.0);
  EXPECT_FLOAT_EQ(playback.firstFrame({.part = Part{0.5, 1.0}}), 15.0f);
  EXPECT_NEAR(playback.firstFrame({.part = Part{0.5, 1.0}, .rate = -1.0}), 45.0,
              0.02);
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

  // One within the file does not lie beside it.
  std::string inside = kWithPicture;
  inside.replace(inside.find("p.png"), 5, "data:image/avif;base64,AAAA");
  std::ofstream(path) << inside;
  resource.reload();
  EXPECT_EQ(resource.status().severity, PhSeverity::Warning);
  EXPECT_NE(resource.status().message.find("cannot be read: image/avif."),
            std::string::npos)
      << resource.status().message;

  std::ofstream(path) << R"({"layers": 3, "w": 1, "h": 1, "op": 1})";
  EXPECT_FALSE(PhLottieResource::claimsFile(path.string()));
  resource.reload();
  EXPECT_EQ(resource.file(), nullptr);
  EXPECT_EQ(resource.status().severity, PhSeverity::Error);
  std::error_code ignored;
  fs::remove_all(folder, ignored);
}

TEST_F(PhLottiePlaybackTest, MarkersAreItsParts) {
  auto lottie = std::make_shared<PhLottie>();
  ASSERT_TRUE(lottie->load(kWithMarkers));
  const auto &markers = lottie->markers();
  ASSERT_EQ(markers.size(), 3u);
  // Only a moment, so until the next.
  EXPECT_EQ(markers[0].name, "in");
  EXPECT_DOUBLE_EQ(markers[0].start, 0.0);
  EXPECT_DOUBLE_EQ(markers[0].duration, 0.5);
  EXPECT_EQ(markers[1].name, "loop");
  EXPECT_DOUBLE_EQ(markers[1].start, 0.5);
  EXPECT_DOUBLE_EQ(markers[1].duration, 0.5);
  EXPECT_EQ(markers[2].name, "out");
  EXPECT_DOUBLE_EQ(markers[2].duration, 0.5);

  playback.setAnimation(lottie);
  playback.seek(1.5);
  playback.setPart(PhLottiePlayback::Part{0.5, 0.5});
  EXPECT_DOUBLE_EQ(playback.duration(), 0.5);
  EXPECT_DOUBLE_EQ(playback.position(), 0.5);
  // Not yet what comes after it.
  EXPECT_LT(playback.frame(), 30.0f);
  EXPECT_GT(playback.frame(), 29.9f);
  playback.restart();
  EXPECT_FLOAT_EQ(playback.frame(), 15.0f);
  playback.play();
  playback.advance(0.75);
  EXPECT_NEAR(playback.frame(), 22.5f, 1e-3f);

  // At its end it goes on with another part, told to.
  playback.setLoop(false);
  playback.advance(1.0);
  EXPECT_EQ(playback.playbackState(), PhPlaybackState::Ended);
  playback.setPart({});
  playback.restart();
  EXPECT_TRUE(playback.isPlaying());
  EXPECT_FLOAT_EQ(playback.frame(), 0.0f);
}

TEST_F(PhLottiePlaybackTest, SlotsAreTheValuesItLeavesOpen) {
  PhLottie lottie;
  ASSERT_TRUE(lottie.load(kWithSlots));
  using Kind = PhLottie::Slot::Kind;
  std::map<std::string, PhLottie::Slot> slots;
  for (const auto &slot : lottie.openValues())
    slots[slot.name] = slot;
  ASSERT_EQ(lottie.openValues().size(), 5u);
  EXPECT_EQ(lottie.openValues()[0].name, "title"); // as the file lists them
  EXPECT_EQ(lottie.openValues()[1].name, "fill");
  EXPECT_EQ(slots["title"].kind, Kind::Text);
  EXPECT_EQ(slots["title"].value.toString(), "a } b\nc");
  EXPECT_EQ(slots["fade"].kind, Kind::Percent);
  EXPECT_DOUBLE_EQ(slots["fade"].value.toDouble(), 40.0);
  EXPECT_EQ(slots["round"].kind, Kind::Number);
  EXPECT_DOUBLE_EQ(slots["round"].value.toDouble(), 5.0);
  EXPECT_EQ(slots["box"].kind, Kind::Point);
  EXPECT_EQ(slots["fill"].kind, Kind::Color);
  // Where it moves, what it begins with.
  const auto fill = slots["fill"].value.getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(fill && fill->size() == 4);
  EXPECT_DOUBLE_EQ((*fill)[0].toDouble(), 0.25);
  EXPECT_DOUBLE_EQ((*fill)[2].toDouble(), 1.0);

  EXPECT_FALSE(lottie.setValues({}));
  EXPECT_FALSE(lottie.setValues({{"unknown", PhVariant(1.0)}}));
  EXPECT_FALSE(lottie.setValues({{"title", PhVariant(1.0)}}));
  EXPECT_TRUE(lottie.setValues({{"round", PhVariant(9.0)}}));
  EXPECT_FALSE(lottie.setValues({{"round", PhVariant(9.0)}}));
  EXPECT_TRUE(lottie.setValues({}));
}

// The name of a gradient may be on all of it or only on its numbers.
TEST_F(PhLottiePlaybackTest, GradientsAndPicturesAreLeftOpenToo) {
  const std::string file =
      R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,"assets":[)"
      R"({"id":"p","w":8,"h":8,"u":"","p":"no.png","e":0,"sid":"logo"}],)"
      R"("layers":[{"ty":2,"refId":"p","ip":0,"op":60,"st":0,"ks":{}},)"
      R"({"ty":4,"ip":0,"op":60,"st":0,"sr":1,"ks":{},"shapes":[)"
      R"({"ty":"rc","p":{"k":[50,50]},"s":{"k":[60,40]},"r":{"k":0}},)"
      R"({"ty":"gf","t":1,"o":{"k":100},"s":{"k":[0,0]},"e":{"k":[100,0]},)"
      R"("g":{"p":3,"sid":"sky","k":{"a":0,"k":[0,1,0,0,0.5,0,1,0,0.5,0,0,1,)"
      R"(0,1,1,0]}}},{"ty":"gs","t":1,"o":{"k":100},"w":{"k":2},)"
      R"("s":{"k":[0,0]},"e":{"k":[100,0]},"g":{"p":2,"k":{"sid":"edge",)"
      R"("a":1,"k":[{"t":0,"s":[0,1,1,1,1,0,0,0]},{"t":60,)"
      R"("s":[0,0,0,0,1,1,1,1]}]}}}]}]})";
  PhLottie lottie;
  ASSERT_TRUE(lottie.load(file));
  using Kind = PhLottie::Slot::Kind;
  std::map<std::string, PhLottie::Slot> slots;
  for (const auto &slot : lottie.openValues())
    slots[slot.name] = slot;
  ASSERT_EQ(slots.size(), 3u);
  EXPECT_EQ(slots["logo"].kind, Kind::Picture);
  ASSERT_EQ(slots["sky"].kind, Kind::Gradient);
  // A hard edge stays one.
  const PhGradient sky({{0.0f, PhColor(1.0f, 0.0f, 0.0f, 1.0f)},
                        {0.5f, PhColor(0.0f, 1.0f, 0.0f, 0.5f)},
                        {0.5f, PhColor(0.0f, 0.0f, 1.0f, 0.5f)},
                        {1.0f, PhColor(0.0f, 0.0f, 1.0f, 0.0f)}});
  EXPECT_EQ(PhGradient::fromPlain(slots["sky"].value), sky);
  ASSERT_EQ(slots["edge"].kind, Kind::Gradient);
  const auto edge = PhGradient::fromPlain(slots["edge"].value);
  ASSERT_TRUE(edge);
  ASSERT_EQ(edge->stops().size(), 2u);
  EXPECT_EQ(edge->stops()[1].color, PhColor(0.0f, 0.0f, 0.0f, 1.0f));

  EXPECT_FALSE(lottie.setValues({{"sky", PhVariant(1.0)}}));
  EXPECT_FALSE(lottie.setValues({{"logo", PhVariant("an id")}}));
  EXPECT_TRUE(lottie.setValues({{"sky", slots["edge"].value}}));
  EXPECT_FALSE(lottie.setValues({{"sky", slots["edge"].value}}));
  EXPECT_TRUE(lottie.setValues({}));
  const std::shared_ptr<const PhImage> image =
      PhImage::createSolid(4, 4, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_TRUE(lottie.setValues({}, {}, {{"logo", image}}));
  EXPECT_FALSE(lottie.setValues({}, {}, {{"logo", image}}));
  EXPECT_TRUE(
      lottie.setValues({}, {}, {{"logo", {image, PhLottie::Fit::Fill}}}));
  EXPECT_FALSE(
      lottie.setValues({}, {}, {{"logo", {image, PhLottie::Fit::Fill}}}));
  EXPECT_TRUE(lottie.setValues({}, {}, {{"logo", PhLottie::Picture()}}));
  EXPECT_FALSE(lottie.setValues({}, {}, {{"sky", image}, {"nobody", image}}));
}
