#include "output/PhMovieRender.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/movie/impl/PhImageSequenceCodec.hpp"
#include "core/PhShowClock.hpp"
#include "gpu/PhGpuServer.hpp"
#include "os/PhFilePath.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhAudioPlayerLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhParticleLayerComponent.hpp"
#include "PhTestDirectories.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

constexpr int kSize = 64;
constexpr const char *kScene = "scenes/show.scene";

struct Written {
  PhMovieFormat format;
  std::vector<std::vector<uint8_t>> frames;
  std::vector<float> sound;
  bool finished = false;
};

// What a writer is given, kept; a slow disk or encoder when `delay` says so.
class MemoryCodec : public PhMovieCodecInterface {
public:
  mutable Written written;
  std::chrono::milliseconds delay{0};
  size_t failsAt = SIZE_MAX;

  const char *name() const override { return "Memory"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> kExtensions{"memory"};
    return kExtensions;
  }
  std::unique_ptr<PhMovieWriter> create(const std::filesystem::path &,
                                        const PhMovieFormat &format,
                                        std::string &) const override {
    written = {};
    written.format = format;
    return std::make_unique<Writer>(*this);
  }

private:
  class Writer : public PhMovieWriter {
  public:
    explicit Writer(const MemoryCodec &codec) : _codec(codec) {}
    bool writeFrame(const uint8_t *rgba) override {
      std::this_thread::sleep_for(_codec.delay);
      auto &written = _codec.written;
      if (written.frames.size() >= _codec.failsAt)
        return false;
      written.frames.emplace_back(rgba, rgba + size_t(written.format.width) *
                                                   written.format.height * 4);
      return true;
    }
    bool writeSound(const float *samples, int frames) override {
      auto &sound = _codec.written.sound;
      sound.insert(sound.end(), samples,
                   samples + size_t(frames) * _codec.written.format.channels);
      return true;
    }
    bool finish() override { return _codec.written.finished = true; }
    std::string error() const override { return "the disk is full"; }

  private:
    const MemoryCodec &_codec;
  };
};

// Says what it was told of time, and takes some.
class Watcher : public PhLayerComponent {
public:
  std::vector<double> steps;
  std::vector<double> mix;
  std::vector<double> content;
  std::chrono::milliseconds busy{0};

protected:
  void onUpdate(double seconds) override {
    std::this_thread::sleep_for(busy);
    steps.push_back(seconds);
    mix.push_back(PhEngine::instance().getSubsystem<PhAudioServer>().mixTime());
    content.push_back(layer()->scene()->contentTime());
  }
};

class PhMovieRenderTest : public ::testing::Test {
protected:
  void SetUp() override {
    PhEngineConfig config = PhEngineConfig::fromEnvironment();
    config.sceneThreads = false;
    if (!PhEngine::instance().initialize(config))
      GTEST_SKIP() << "engine init failed";
    if (!PhEngine::instance().getSubsystem<PhGpuServer>().device())
      GTEST_SKIP() << "no GPU";
    codec = std::make_shared<MemoryCodec>();
    PhMovieCodecs().add(codec);
    scene = std::make_shared<PhSceneComposite>();
    canvasLayer =
        scene->rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize({float(kSize), float(kSize)});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    canvas->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvasLayer->addComponent(canvas);
    watcher = std::make_shared<Watcher>();
    canvasLayer->addComponent(watcher);
    ASSERT_TRUE(
        PhEngine::instance().getSubsystem<PhSceneServer>().registerScene(
            kScene, scene));
    settings.scenes = {kScene};
    settings.file = "show.memory";
    settings.frameRate = PhFrameRatio{30, 1};
    settings.duration = 1.0;
  }

  void TearDown() override {
    if (codec) {
      PhMovieCodecs().remove("Memory");
      PhEngine::instance().getSubsystem<PhSceneServer>().unregisterScene(
          kScene);
    }
    watcher.reset();
    scene.reset();
    PhEngine::instance().finalize();
  }

  // Rain, seeded: where every drop is follows from the time alone.
  void addParticles() {
    PhParticleSettings rain;
    rain.rate = 200.0f;
    rain.maxParticles = 1000;
    auto asset = std::make_shared<PhParticleResource>();
    asset->setSettings(rain);
    auto emitter = std::make_shared<PhParticleLayerComponent>();
    emitter->setParticles(PhRef<PhParticleResource>(asset));
    emitter->setPixelsPerUnit(16.0f);
    canvasLayer->addChild(std::make_unique<PhLayer>("Rain"))
        ->addComponent(emitter);
    kept.push_back(asset);
  }

  PhMovieRenderSettings settings;
  std::shared_ptr<MemoryCodec> codec;
  std::shared_ptr<PhSceneComposite> scene;
  PhLayer *canvasLayer = nullptr;
  std::shared_ptr<Watcher> watcher;
  std::vector<std::shared_ptr<PhObject>> kept;
};

int brightPixels(const std::vector<uint8_t> &frame) {
  int count = 0;
  for (size_t i = 0; i < frame.size(); i += 4)
    count += frame[i] > 20 ? 1 : 0;
  return count;
}

TEST_F(PhMovieRenderTest, EveryFrameIsOfItsOwnMoment) {
  settings.frameRate = PhFrameRatio{30000, 1001};
  // Slower than real time, both to make and to write.
  watcher->busy = 40ms;
  codec->delay = 10ms;
  int told = 0;
  const PhDiagnostic result =
      phRenderMovie(settings, [&](const PhMovieRenderProgress &progress) {
        EXPECT_EQ(progress.frame, ++told);
        EXPECT_EQ(progress.frames, 30);
        return true;
      });
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const Written &written = codec->written;
  EXPECT_TRUE(written.finished);
  EXPECT_EQ(written.format.width, kSize);
  ASSERT_EQ(written.frames.size(), 30u);
  // 1.001 seconds of it, to the sample.
  EXPECT_EQ(written.sound.size() / written.format.channels,
            size_t(std::llround(written.format.sampleRate * 1.001)));

  ASSERT_EQ(watcher->steps.size(), 30u);
  constexpr double kFrame = 1001.0 / 30000.0;
  for (size_t i = 0; i < watcher->steps.size(); ++i) {
    EXPECT_NEAR(watcher->steps[i], kFrame, 1e-8) << i;
    EXPECT_NEAR(watcher->mix[i], double(i) * kFrame, 3e-5) << i;
    // As the last frame was drawn.
    EXPECT_NEAR(watcher->content[i], double(i) * kFrame, 1e-6) << i;
  }
}

TEST_F(PhMovieRenderTest, TwoRendersAreTheSame) {
  addParticles();
  ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  const auto first = codec->written.frames;
  ASSERT_EQ(first.size(), 30u);
  EXPECT_GT(brightPixels(first.back()), 20);
  EXPECT_NE(first[10], first[20]);

  // From the beginning again, on a machine with less to spare.
  TearDown();
  SetUp();
  addParticles();
  watcher->busy = 15ms;
  ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  ASSERT_EQ(codec->written.frames.size(), first.size());
  for (size_t i = 0; i < first.size(); ++i)
    EXPECT_EQ(codec->written.frames[i], first[i]) << i;
}

TEST_F(PhMovieRenderTest, APartIsWhatTheWholeHasThere) {
  addParticles();
  ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  const auto whole = codec->written.frames;
  ASSERT_EQ(whole.size(), 30u);

  TearDown();
  SetUp();
  addParticles();
  settings.start = 0.5;
  settings.duration = 0.2;
  ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  EXPECT_EQ(codec->written.format.firstFrame, 15);
  ASSERT_EQ(codec->written.frames.size(), 6u);
  for (size_t i = 0; i < 6; ++i)
    EXPECT_EQ(codec->written.frames[i], whole[15 + i]) << i;
}

TEST_F(PhMovieRenderTest, ASoundIsOnItsSample) {
  const int rate =
      PhEngine::instance().getSubsystem<PhAudioServer>().sampleRate();
  // Silence, and one click half a second in.
  std::vector<float> samples(size_t(rate), 0.0f);
  samples[size_t(rate) / 2] = 0.5f;
  PhByteArray wav;
  ASSERT_TRUE(
      PhEncodeAudio({samples.data(), samples.size(), 1, rate}, "wav", wav));
  const auto file = phTestFile("click.wav");
  std::ofstream(file, std::ios::binary)
      .write(reinterpret_cast<const char *>(wav.data()),
             std::streamsize(wav.size()));
  auto clip = std::make_shared<PhAudioClipResource>();
  clip->setSourcePath(PhFilePath::toUtf8(file));
  auto player = std::make_shared<PhAudioPlayerLayerComponent>();
  player->setClip(PhRef<PhAudioClipResource>(clip));
  player->setPlayOnStart(true);
  canvasLayer->addComponent(player);

  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const Written &written = codec->written;
  const int channels = written.format.channels;
  const auto loudest = std::ranges::max_element(
      written.sound, {}, [](float v) { return std::abs(v); });
  ASSERT_NE(loudest, written.sound.end());
  EXPECT_GT(std::abs(*loudest), 0.2f);
  EXPECT_NEAR(double(loudest - written.sound.begin()) / channels, rate / 2.0,
              rate / 30.0);
}

TEST_F(PhMovieRenderTest, StoppedItEndsThere) {
  const PhDiagnostic result =
      phRenderMovie(settings, [](const PhMovieRenderProgress &progress) {
        return progress.frame < 5;
      });
  EXPECT_EQ(result.severity, PhSeverity::Warning);
  EXPECT_NE(result.message.find("Stopped there, of 30"), std::string::npos)
      << result.message;
  EXPECT_EQ(codec->written.frames.size(), 5u);
  EXPECT_TRUE(codec->written.finished);
}

TEST_F(PhMovieRenderTest, AWriterThatFailsEndsItWithItsReason) {
  codec->failsAt = 3;
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Error);
  EXPECT_NE(result.message.find("after 3 of 30 frames: the disk is full"),
            std::string::npos)
      << result.message;
}

TEST_F(PhMovieRenderTest, WhatCannotBeRenderedSaysWhy) {
  const auto why = [&](auto change) {
    PhMovieRenderSettings asked = settings;
    change(asked);
    const PhDiagnostic result = phRenderMovie(asked);
    EXPECT_EQ(result.severity, PhSeverity::Error);
    return result.message;
  };
  EXPECT_NE(why([](auto &s) { s.file = "show.xyz"; }).find("'.xyz'"),
            std::string::npos);
  EXPECT_NE(why([](auto &s) { s.duration = 0.0; }).find("duration"),
            std::string::npos);
  EXPECT_NE(
      why([](auto &s) { s.view = "Nope"; }).find("no canvas or camera 'Nope'"),
      std::string::npos);
  EXPECT_NE(why([](auto &s) { s.scenes.clear(); }).find("no scene"),
            std::string::npos);
}

TEST_F(PhMovieRenderTest, PicturesAreNumberedWithTheirSoundBeside) {
  const auto folder = phTestFile("shot.png").parent_path() / "take";
  settings.file = PhFilePath::toUtf8(folder / "shot.###.png");
  settings.start = 0.1;
  settings.duration = 0.1;
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  for (const char *name : {"shot.003.png", "shot.004.png", "shot.005.png"}) {
    PhImage image;
    ASSERT_TRUE(PhReadImage(PhFilePath::toUtf8(folder / name), image)) << name;
    EXPECT_EQ(image.width(), kSize);
  }
  EXPECT_FALSE(std::filesystem::exists(folder / "shot.006.png"));
  EXPECT_EQ(
      std::filesystem::file_size(folder / "shot.wav"),
      44u +
          size_t(
              PhEngine::instance().getSubsystem<PhAudioServer>().sampleRate()) /
              10 *
              PhEngine::instance()
                  .getSubsystem<PhAudioServer>()
                  .format()
                  .channels *
              4);
}

TEST(PhImageSequenceCodecTest, NamesItsFiles) {
  using Codec = PhImageSequenceCodec;
  EXPECT_EQ(Codec::framePath("a/shot.png", 7), "a/shot.0007.png");
  EXPECT_EQ(Codec::framePath("a/shot_##.png", 123), "a/shot_123.png");
  EXPECT_EQ(Codec::framePath("a/#####.png", 7), "a/00007.png");
  EXPECT_EQ(Codec::soundPath("a/shot.####.png"), "a/shot.wav");
  EXPECT_EQ(Codec::soundPath("a/shot_##.png"), "a/shot.wav");
  EXPECT_EQ(Codec::soundPath("a/#####.png"), "a/sound.wav");
}

} // namespace
