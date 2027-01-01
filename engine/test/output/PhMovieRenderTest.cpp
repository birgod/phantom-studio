#include "output/PhMovieRender.hpp"

#include "PhEngine.hpp"
#include "audio/device/PhAudioServer.hpp"
#include "codec/PhCodecs.hpp"
#include "codec/image/impl/PhCryptomatte.hpp"
#include "codec/image/impl/PhExrWriter.hpp"
#include "codec/movie/impl/PhImageSequenceCodec.hpp"
#include "core/PhGaussianSplats.hpp"
#include "core/PhImage.hpp"
#include "core/PhPointCloud.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "core/PhProviderServer.hpp"
#include "core/PhShowClock.hpp"
#include "gpu/PhGpuServer.hpp"
#include "math/PhHalf.hpp"
#include "os/PhFilePath.hpp"
#include "output/PhMovieRenderReport.hpp"
#include "output/PhMovieRenderServer.hpp"
#include "output/PhThingShares.hpp"
#include "render/PhPictureSample.hpp"
#include "render/PhSceneShot.hpp"
#include "render/PhShotRenderer.hpp"
#include "render/PhToneMapping.hpp"
#include "resource/3d/PhGaussianSplatResource.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/3d/PhPointCloudResource.hpp"
#include "resource/3d/PhUnlitMaterial3dResource.hpp"
#include "resource/PhResourceServer.hpp"
#include "resource/audio/PhAudioClipResource.hpp"
#include "resource/media/PhMovieResource.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/components/PhCameraComponent2d.hpp"
#include "scene/2d/components/PhSpriteComponent2d.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhBloomComponent3d.hpp"
#include "scene/3d/components/PhBouncedLightComponent3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"
#include "scene/3d/components/PhEnvironmentComponent3d.hpp"
#include "scene/3d/components/PhFieldEmitterComponent3d.hpp"
#include "scene/3d/components/PhGaussianSplatRendererComponent3d.hpp"
#include "scene/3d/components/PhLightComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhParticleComponent3d.hpp"
#include "scene/3d/components/PhPointCloudRendererComponent3d.hpp"
#include "scene/3d/components/PhPointLinksComponent3d.hpp"
#include "scene/3d/components/PhScreenReflectionsComponent3d.hpp"
#include "scene/3d/components/PhTemporalAntialiasComponent3d.hpp"
#include "scene/3d/components/PhVolumeFieldComponent3d.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/components/PhAudioPlayerLayerComponent.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhLottieLayerComponent.hpp"
#include "scene/composite/components/PhMediaPlayerLayerComponent.hpp"
#include "scene/composite/components/PhMotionBlurLayerComponent.hpp"
#include "scene/composite/components/PhParticleLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhShineLayerComponent.hpp"
#include "scene/composite/components/PhSolidColorLayerComponent.hpp"
#include "scene/composite/components/PhTimelineLayerComponent.hpp"
#include "scene/composite/components/PhWipeLayerComponent.hpp"
#include "PhTestDirectories.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include <Eigen/Core>
#include <Eigen/Dense>
#include <gtest/gtest.h>
#include <miniz.h>

using namespace std::chrono_literals;

namespace {

constexpr int kSize = 64;
constexpr const char *kScene = "scenes/show.scene";

struct Written {
  PhMovieFormat format;
  std::vector<std::vector<uint8_t>> frames;
  std::vector<float> sound;
  // Of the last frame.
  std::vector<float> distances;
  std::vector<uint16_t> normals;
  std::vector<PhMoviePasses::Share> shares;
  std::vector<std::string> names;
  int samples = 0;
  bool finished = false;
};

// What a writer is given, kept; a slow disk or encoder when `delay` says so.
class MemoryCodec : public PhMovieCodecInterface {
public:
  mutable Written written;
  std::chrono::milliseconds delay{0};
  size_t failsAt = SIZE_MAX;
  bool light = false; // what it asks its pictures as
  bool halfFloats = false;
  bool isDeep = false; // whether it takes passes

  const char *name() const override { return "Memory"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> kExtensions{"memory"};
    return kExtensions;
  }
  bool accept(const std::filesystem::path &, PhMovieFormat &format,
              std::string &) const override {
    if (light)
      format.color.transfer = PhColorTransfer::Linear;
    format.halfFloats = halfFloats;
    return true;
  }
  bool takesPasses(const std::filesystem::path &) const override {
    return isDeep;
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
      written.frames.emplace_back(
          rgba, rgba + size_t(written.format.width) * written.format.height *
                           phMovieBytesPerPixel(written.format));
      return true;
    }
    void givePasses(const PhMoviePasses &passes) override {
      auto &written = _codec.written;
      const size_t count =
          size_t(written.format.width) * written.format.height * 4;
      if (passes.distances)
        written.distances.assign(passes.distances, passes.distances + count);
      if (passes.normals)
        written.normals.assign(passes.normals, passes.normals + count);
      written.shares.assign(
          passes.shares, passes.shares + count / 4 * PhMoviePasses::MostThings);
      written.names = *passes.names;
      written.samples = passes.samples;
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
  std::function<void()> also; // done as well

protected:
  void onUpdate(double seconds) override {
    if (also)
      also();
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

  // A box over the left half of the canvas.
  PhLayer *addBox(const PhColor &color, float opacity) {
    auto *box = canvasLayer->addChild(std::make_unique<PhLayer>("Half"));
    box->setSize({float(kSize) / 2, float(kSize)});
    box->setPosition({-float(kSize) / 4, 0.0f});
    box->setOpacity(opacity);
    auto fill = std::make_shared<PhSolidColorLayerComponent>();
    fill->setColor(color);
    box->addComponent(fill);
    box->addComponent(std::make_shared<PhRendererLayerComponent>());
    return box;
  }

  // A player of silence with one click in it, `at` seconds in.
  std::shared_ptr<PhAudioPlayerLayerComponent> addClick(double at) {
    std::vector<float> samples(size_t(sampleRate()), 0.0f);
    samples[size_t(at * sampleRate())] = 0.5f;
    return addSound(*canvasLayer, samples);
  }
  static int sampleRate() {
    return PhEngine::instance().getSubsystem<PhAudioServer>().sampleRate();
  }
  std::shared_ptr<PhAudioPlayerLayerComponent>
  addSound(PhLayer &layer, const std::vector<float> &samples) {
    const int rate = sampleRate();
    PhByteArray wav;
    if (!PhEncodeAudio({samples.data(), samples.size(), 1, rate}, "wav", wav))
      return nullptr;
    const auto file = phTestFile("click.wav");
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char *>(wav.data()),
               std::streamsize(wav.size()));
    auto clip = std::make_shared<PhAudioClipResource>();
    clip->setSourcePath(PhFilePath::toUtf8(file));
    kept.push_back(clip);
    auto player = std::make_shared<PhAudioPlayerLayerComponent>();
    player->setClip(PhRef<PhAudioClipResource>(clip));
    player->setPlayOnStart(false);
    layer.addComponent(player);
    return player;
  }
  // The sound written, a moment in.
  float soundAt(double seconds) const {
    const Written &written = codec->written;
    const auto frame = size_t(seconds * written.format.sampleRate);
    return written.sound.at(frame * written.format.channels);
  }

  // Where the click is in what was written, in seconds; -1 for none.
  double clickAt() const {
    const Written &written = codec->written;
    const auto loudest = std::ranges::max_element(
        written.sound, {}, [](float v) { return std::abs(v); });
    if (loudest == written.sound.end() || std::abs(*loudest) < 0.2f)
      return -1.0;
    return double((loudest - written.sound.begin()) / written.format.channels) /
           written.format.sampleRate;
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

// A card that shines on the floor it stands on.
std::shared_ptr<PhScene3d> litRoom() {
  auto room = std::make_shared<PhScene3d>();
  room->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  room->setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  const auto add = [&](const char *name, const PhVector3f &at) {
    auto *node = room->rootNode()->createChild(name);
    node->transform().setPosition(at);
    return node;
  };
  auto *eye = add("Eye", {0.0f, 1.6f, -5.0f});
  eye->transform().lookAt(PhVector3f(0.0f, 0.4f, 0.0f));
  eye->addComponent(std::make_shared<PhCameraComponent3d>());
  // Without any lamp a scene is given one.
  auto lamp = std::make_shared<PhLightComponent3d>();
  lamp->setIntensity(0.0f);
  add("Lamp", {})->addComponent(lamp);
  const auto box = [&](const char *name, const PhVector3f &sides,
                       const PhVector3f &at,
                       std::shared_ptr<PhMaterial3dResource> look) {
    auto *node = add(name, at);
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z()))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(look));
    node->addComponent(renderer);
  };
  auto shining = std::make_shared<PhUnlitMaterial3dResource>();
  shining->setBaseColor(PhColor(4.0f, 4.0f, 4.0f, 1.0f));
  box("Card", {2.4f, 1.6f, 0.5f}, {0.0f, 0.8f, 0.25f}, shining);
  auto gray = std::make_shared<PhPbrMaterial3dResource>();
  gray->setBaseColor(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  box("Floor", {30.0f, 1.0f, 30.0f}, {0.0f, -0.5f, 0.0f}, gray);
  return room;
}

// How bright a picture's lower quarter is, where only the floor is.
double floorOf(const std::vector<uint8_t> &frame) {
  double sum = 0.0;
  for (size_t i = frame.size() * 3 / 4; i < frame.size(); i += 4)
    sum += frame[i + 1];
  return sum / (double(frame.size()) / 16.0);
}

double differenceOf(const std::vector<uint8_t> &a,
                    const std::vector<uint8_t> &b) {
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    sum += std::abs(int(a[i]) - int(b[i]));
  return sum / double(a.size());
}

// At some sizes the smallest picture a glow is made of takes less memory than
// what is kept apart from a buffer, and it was given the same.
TEST_F(PhMovieRenderTest, AGlowIsThereAtAnySize) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto room = litRoom();
  room->rootNode()->createChild("Glow")->addComponent(
      std::make_shared<PhBloomComponent3d>());
  ASSERT_TRUE(scenes.registerScene("scenes/lit.scene", room));
  settings.scenes = {"scenes/lit.scene"};
  settings.duration = 0.2;
  for (const auto &[width, height] :
       {std::pair{64, 64}, {128, 128}, {640, 640}, {960, 540}, {1280, 720}}) {
    SCOPED_TRACE(std::format("{}x{}", width, height));
    settings.width = width;
    settings.height = height;
    const PhDiagnostic result = phRenderMovie(settings);
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const auto &frames = codec->written.frames;
    ASSERT_EQ(frames.size(), 6u);
    EXPECT_GT(brightPixels(frames[0]), width * height / 20);
    for (size_t i = 1; i < frames.size(); ++i)
      EXPECT_NEAR(brightPixels(frames[i]), brightPixels(frames[0]),
                  width * height / 50)
          << i;
  }
  scenes.unregisterScene("scenes/lit.scene");
}

// What is made up over several pictures is there in the first of a movie, of a
// part of it and after a cut.
TEST_F(PhMovieRenderTest, NoPictureIsStillSettling) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto room = litRoom();
  auto *effects = room->rootNode()->createChild("Effects");
  effects->addComponent(std::make_shared<PhBouncedLightComponent3d>());
  effects->addComponent(std::make_shared<PhScreenReflectionsComponent3d>());
  effects->addComponent(std::make_shared<PhTemporalAntialiasComponent3d>());
  ASSERT_TRUE(scenes.registerScene("scenes/lit.scene", room));
  settings.scenes = {"scenes/lit.scene"};
  settings.width = settings.height = 128;
  settings.duration = 1.0;
  ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  const auto whole = codec->written.frames;
  ASSERT_EQ(whole.size(), 30u);
  const double settled = floorOf(whole.back());
  EXPECT_GT(settled, 10.0);
  EXPECT_NEAR(floorOf(whole.front()), settled, 0.05 * settled);
  EXPECT_LT(differenceOf(whole.front(), whole.back()), 1.5);

  settings.start = 0.5;
  settings.duration = 0.1;
  ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  ASSERT_EQ(codec->written.frames.size(), 3u);
  EXPECT_NEAR(floorOf(codec->written.frames.front()), settled, 0.05 * settled);
  EXPECT_LT(differenceOf(codec->written.frames.front(), whole[15]), 1.5);

  // From behind the card it is the same to see, and the way there is a cut.
  settings.duration = 0.2;
  auto *eye = dynamic_cast<PhNode3d *>(room->rootNode()->findChildNode("Eye"));
  ASSERT_NE(eye, nullptr);
  ASSERT_EQ(phRenderMovie(settings,
                          [&](const PhMovieRenderProgress &progress) {
                            if (progress.frame == 3) {
                              eye->transform().setPosition({0.0f, 1.6f, 5.5f});
                              eye->transform().lookAt(
                                  PhVector3f(0.0f, 0.4f, 0.5f));
                            }
                            return true;
                          })
                .severity,
            PhSeverity::Ok);
  ASSERT_EQ(codec->written.frames.size(), 6u);
  for (size_t i = 0; i < 6; ++i)
    EXPECT_NEAR(floorOf(codec->written.frames[i]), settled, 0.05 * settled)
        << i;
  scenes.unregisterScene("scenes/lit.scene");
}

TEST_F(PhMovieRenderTest, ASoundIsOnItsSample) {
  auto player = addClick(0.5);
  ASSERT_NE(player, nullptr);
  player->setPlayOnStart(true);

  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  EXPECT_NEAR(clickAt(), 0.5, 1.0 / 30.0);
}

// A movie that goes faster, rendered however long its frames take: all of its
// sound is there, each sample from where the movie is by then.
TEST_F(PhMovieRenderTest, AMovieAtAnotherSpeedIsInItsPlace) {
  const int rate =
      PhEngine::instance().getSubsystem<PhAudioServer>().sampleRate();
  const auto file = phTestFile("ramp.mov");
  // Every sample holds a quarter of its time.
  const std::string make =
      "ffmpeg -v error -y -f lavfi -i color=c=gray:s=64x64:r=30:d=3 "
      "-f lavfi -i \"aevalsrc=0.25*t|0.25*t:s=" +
      std::to_string(rate) + ":d=3\" -c:v mjpeg -c:a pcm_f32le -shortest \"" +
      PhFilePath::toUtf8(file) + "\"";
  if (std::system(make.c_str()) != 0)
    GTEST_SKIP() << "ffmpeg is not available to make a test movie";
  auto movie = std::make_shared<PhMovieResource>();
  movie->setSourcePath(PhFilePath::toUtf8(file));
  kept.push_back(movie);
  auto player = std::make_shared<PhMediaPlayerLayerComponent>();
  player->setSource(std::static_pointer_cast<PhResource>(movie));
  player->setRate(2.0);
  player->setKeepPitch(false);
  canvasLayer->addComponent(player);
  watcher->busy = 10ms;

  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const Written &written = codec->written;
  const auto frames = written.sound.size() / written.format.channels;
  ASSERT_EQ(frames, size_t(rate));
  size_t first = 0;
  while (first < frames && written.sound[first * written.format.channels] == 0)
    ++first;
  EXPECT_LT(first, size_t(rate / 5));
  for (size_t i = first + 200; i < frames; ++i)
    ASSERT_NEAR(written.sound[i * written.format.channels],
                0.25 * 2.0 * double(i - first) / rate, 2e-3)
        << i - first;
}

TEST_F(PhMovieRenderTest, ATimelineWithinAnotherIsInItsPlace) {
  auto player = addClick(0.2);
  ASSERT_NE(player, nullptr);
  auto *box = canvasLayer->addChild(std::make_unique<PhLayer>("Box"));
  box->setSize({float(kSize), float(kSize)});
  box->setOpacity(0.0f);
  auto white = std::make_shared<PhSolidColorLayerComponent>();
  white->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  box->addComponent(white);
  box->addComponent(std::make_shared<PhRendererLayerComponent>());

  // The box and the click 0.2 seconds into a part that begins at 0.3.
  PhTimeline inner;
  auto &shown = inner.addTrack(PhTimelineTrackKind::Animation);
  shown.target = box->id();
  auto &keys = shown.clips.emplace_back().animation.track("opacity", "float");
  keys.ensureChannels(1);
  keys.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Constant});
  keys.channel(0).insertKey({0.2, 1.0, PhKeyInterp::Constant});
  const auto clipOf = [](const PhObject &played, double start, double length) {
    PhTimelineClip clip;
    clip.reference = played.id();
    clip.start = start;
    clip.duration = length;
    return clip;
  };
  inner.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back(clipOf(*player, 0.0, 0.6));
  auto part = std::make_shared<PhTimelineLayerComponent>();
  part->setAutoPlay(false);
  part->setTimeline(inner);
  canvasLayer->addComponent(part);
  PhTimeline outer;
  outer.addTrack(PhTimelineTrackKind::Timeline)
      .clips.push_back(clipOf(*part, 0.3, 0.7));
  auto show = std::make_shared<PhTimelineLayerComponent>();
  show->setAutoPlay(true);
  show->setTimeline(outer);
  canvasLayer->addComponent(show);

  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  ASSERT_EQ(codec->written.frames.size(), 30u);
  for (size_t i = 0; i < 30; ++i)
    EXPECT_EQ(brightPixels(codec->written.frames[i]) > 0, i >= 15) << i;
  EXPECT_NEAR(clickAt(), 0.5, 0.002);
}

// A scene of its own that a timeline of the first plays.
TEST_F(PhMovieRenderTest, ASceneATimelinePlaysBeginsWhereItsClipDoes) {
  auto part = std::make_shared<PhSceneComposite>();
  auto *layer = part->rootLayer()->addChild(std::make_unique<PhLayer>("Part"));
  auto inPart = std::make_shared<Watcher>();
  layer->addComponent(inPart);
  // Its own timeline, which moves what is in it.
  auto *moved = layer->addChild(std::make_unique<PhLayer>("Moved"));
  PhTimeline inner;
  auto &track = inner.addTrack(PhTimelineTrackKind::Animation);
  track.target = moved->id();
  auto &keys = track.clips.emplace_back().animation.track("opacity", "float");
  keys.ensureChannels(1);
  keys.channel(0).insertKey({0.0, 0.0, PhKeyInterp::Linear});
  keys.channel(0).insertKey({1.0, 1.0, PhKeyInterp::Linear});
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setTimeline(inner);
  layer->addComponent(timeline);
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  ASSERT_TRUE(scenes.registerScene("scenes/part.scene", part));
  settings.scenes.push_back("scenes/part.scene");

  auto show = std::make_shared<PhTimelineLayerComponent>();
  canvasLayer->addComponent(show);
  const auto render = [&](std::vector<double> starts) {
    PhTimeline outer;
    auto &clips = outer.addTrack(PhTimelineTrackKind::Scene).clips;
    for (const double start : starts)
      clips.push_back(
          {.start = start, .duration = 0.3, .reference = part->id()});
    outer.setDuration(1.0);
    show->setTimeline(outer);
    const PhDiagnostic result = phRenderMovie(settings);
    EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  };

  // Once at the very beginning, and once more: from its beginning again.
  render({0.0, 0.5});
  ASSERT_EQ(inPart->mix.size(), 18u);
  for (size_t i = 0; i < 18; ++i) {
    const double in = double(i % 9) / 30.0;
    EXPECT_NEAR(inPart->mix[i], (i < 9 ? 0.0 : 0.5) + in, 1e-4) << i;
    EXPECT_NEAR(inPart->steps[i], 1.0 / 30.0, 1e-6) << i;
    // As the last frame was drawn; what it shows is no other the second time.
    if (i % 9 > 0)
      EXPECT_NEAR(inPart->content[i], in, 1e-6) << i;
  }
  // Stopped where its clip ends, with its timeline as far as that.
  EXPECT_EQ(part->sceneState(), PhScene::SceneState::Stopped);
  EXPECT_NEAR(moved->opacity(), 8.0 / 30.0, 1e-4);

  inPart.reset();
  timeline.reset();
  scenes.unregisterScene("scenes/part.scene");
}

// What a clip plays of another scene fades with the clip, whatever plays it.
TEST_F(PhMovieRenderTest, ASceneATimelinePlaysFadesWithItsClip) {
  auto part = std::make_shared<PhSceneComposite>();
  auto *layer = part->rootLayer()->addChild(std::make_unique<PhLayer>("Part"));
  auto tone = addSound(*layer, std::vector<float>(size_t(sampleRate()), 0.5f));
  ASSERT_NE(tone, nullptr);
  tone->setPlayOnStart(true);
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  ASSERT_TRUE(scenes.registerScene("scenes/part.scene", part));
  settings.scenes.push_back("scenes/part.scene");

  PhTimeline outer;
  outer.addTrack(PhTimelineTrackKind::Scene).clips = {
      {.start = 0.0, .duration = 0.4, .reference = part->id(), .fadeOut = 0.2},
      {.start = 0.5, .duration = 0.3, .reference = part->id(), .fadeIn = 0.2}};
  outer.setDuration(1.0);
  auto show = std::make_shared<PhTimelineLayerComponent>();
  show->setTimeline(outer);
  canvasLayer->addComponent(show);
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;

  const float half = 0.5f * std::sqrt(0.5f);
  EXPECT_NEAR(soundAt(0.15), 0.5f, 1e-3f);
  EXPECT_NEAR(soundAt(0.3), half, 1e-2f);
  EXPECT_NEAR(soundAt(0.45), 0.0f, 1e-3f);
  EXPECT_NEAR(soundAt(0.51), 0.0f, 0.05f);
  EXPECT_NEAR(soundAt(0.6), half, 1e-2f);
  EXPECT_NEAR(soundAt(0.75), 0.5f, 1e-3f);
  EXPECT_NEAR(soundAt(0.85), 0.0f, 1e-3f);

  tone.reset();
  scenes.unregisterScene("scenes/part.scene");
}

// Its sound and its timeline go by a clock that a paused scene does not stop.
TEST_F(PhMovieRenderTest, APausedSceneGoesOnWhereItWas) {
  auto part = std::make_shared<PhSceneComposite>();
  auto *layer = part->rootLayer()->addChild(std::make_unique<PhLayer>("Part"));
  // As loud as it is far in, so what is heard says where it is.
  std::vector<float> ramp(size_t(sampleRate()) * 2);
  for (size_t i = 0; i < ramp.size(); ++i)
    ramp[i] = float(i) / float(sampleRate()) * 0.5f;
  auto sound = addSound(*layer, ramp);
  ASSERT_NE(sound, nullptr);
  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  PhTimeline plays;
  plays.addTrack(PhTimelineTrackKind::Audio)
      .clips.push_back({.duration = 2.0, .reference = sound->id()});
  timeline->setTimeline(plays);
  layer->addComponent(timeline);
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  ASSERT_TRUE(scenes.registerScene("scenes/part.scene", part));
  settings.scenes.push_back("scenes/part.scene");
  watcher->also = [&, frame = 0]() mutable {
    if (frame == 9)
      scenes.pauseScene(part->id());
    if (frame == 18)
      scenes.resumeScene(part->id());
    ++frame;
  };
  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;

  const float begins = 0.2f * 0.5f - soundAt(0.2);
  EXPECT_NEAR(begins, 0.0f, 0.05f);
  EXPECT_FLOAT_EQ(soundAt(0.45), 0.0f);
  EXPECT_FLOAT_EQ(soundAt(0.55), 0.0f);
  EXPECT_NEAR(soundAt(0.9), (0.9f - 0.3f) * 0.5f - begins, 0.02f);
  EXPECT_NEAR(timeline->player().time(), 0.7, 0.07);

  sound.reset();
  timeline.reset();
  scenes.unregisterScene("scenes/part.scene");
}

// White from 0.2 seconds on, and begun by a timeline at 0.3.
TEST_F(PhMovieRenderTest, ALottieIsOnItsTimelinesFrame) {
  const auto file = phTestFile("white.json");
  std::ofstream(file)
      << R"({"v":"5.7.0","fr":60,"ip":0,"op":60,"w":64,"h":64,"layers":[)"
         R"({"ty":4,"ip":12,"op":60,"st":0,"sr":1,"ks":{},"shapes":[)"
         R"({"ty":"rc","d":1,"s":{"a":0,"k":[128,128]},"p":{"a":0,"k":[0,0]},)"
         R"("r":{"a":0,"k":0}},{"ty":"fl","c":{"a":0,"k":[1,1,1]},)"
         R"("o":{"a":0,"k":100}}]}]})";
  auto animation = std::make_shared<PhLottieResource>();
  animation->setSourcePath(PhFilePath::toUtf8(file));
  animation->load();
  ASSERT_EQ(animation->status().severity, PhSeverity::Ok);
  kept.push_back(animation);
  auto *shown = canvasLayer->addChild(std::make_unique<PhLayer>("Lottie"));
  shown->setSize({float(kSize), float(kSize)});
  auto lottie = std::make_shared<PhLottieLayerComponent>();
  lottie->setAnimation(PhRef<PhLottieResource>(animation));
  lottie->setPlayOnStart(false);
  shown->addComponent(lottie);
  shown->addComponent(std::make_shared<PhRendererLayerComponent>());

  PhTimeline timeline;
  PhTimelineClip clip;
  clip.reference = lottie->id();
  clip.start = 0.3;
  clip.duration = 0.7;
  timeline.addTrack(PhTimelineTrackKind::Media).clips.push_back(clip);
  auto show = std::make_shared<PhTimelineLayerComponent>();
  show->setAutoPlay(true);
  show->setTimeline(timeline);
  canvasLayer->addComponent(show);

  const PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  ASSERT_EQ(codec->written.frames.size(), 30u);
  for (size_t i = 0; i < 30; ++i)
    EXPECT_EQ(brightPixels(codec->written.frames[i]) > 0, i >= 15) << i;
}

// One channel of the pixel at x in the middle row of a picture of halves.
float lightAt(const std::vector<uint8_t> &frame, int x, int channel) {
  uint16_t bits = 0;
  std::memcpy(&bits,
              frame.data() + (size_t(kSize / 2) * kSize + size_t(x)) * 8 +
                  channel * 2,
              2);
  return float(Eigen::numext::bit_cast<Eigen::half>(bits));
}

TEST(PhMovieRenderReportTest, IsReadBackAsItWasSaid) {
  using Report = PhMovieRenderReport;
  const auto progress = Report::readProgress(Report::line({12, 600}));
  ASSERT_TRUE(progress);
  EXPECT_EQ(progress->frame, 12);
  EXPECT_EQ(progress->frames, 600);
  for (const auto &result :
       {PhDiagnostic::ok("Rendered 3 frames."), PhDiagnostic::warning("Late."),
        PhDiagnostic::error("Cannot render: why.")}) {
    EXPECT_FALSE(Report::readProgress(Report::line(result)));
    const auto back = Report::readResult(Report::line(result));
    ASSERT_TRUE(back);
    EXPECT_EQ(*back, result);
  }
  // What else a program prints is neither.
  for (const char *line : {"", "frame", "frame 1/", "frame x/2", "frame 1/2 3",
                           "warning: a library's", "render"}) {
    EXPECT_FALSE(Report::readProgress(line)) << line;
    EXPECT_FALSE(Report::readResult(line)) << line;
  }
}

TEST_F(PhMovieRenderTest, WhatCannotBeRenderedInTheBackgroundSaysWhyAtOnce) {
  auto &renders = PhEngine::instance().getSubsystem<PhMovieRenderServer>();
  PhMovieRenderSettings wanted;
  wanted.scenes = {"assets://Show.asset"};
  wanted.file = "show.png";
  wanted.duration = 1.0;
  const PhMovieRenderJob job = renders.findJob(renders.render(wanted));
  EXPECT_EQ(job.state, PhMovieRenderState::Failed);
  EXPECT_NE(job.result.message.find("no project is open"), std::string::npos)
      << job.result.message;
  EXPECT_FALSE(renders.isRendering());
  EXPECT_EQ(renders.findJob(job.id + 1).id, 0u);
}

TEST_F(PhMovieRenderTest, LightIsWhatTheColoursStandFor) {
  codec->light = true;
  addBox(PhColor(0.5f, 1.0f, 0.0f, 1.0f), 1.0f);
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
    if (mode == PhSceneColorMode::Hdr) {
      TearDown();
      SetUp();
      codec->light = true;
      addBox(PhColor(0.5f, 1.0f, 0.0f, 1.0f), 1.0f);
    }
    scene->setColorMode(mode);
    settings.duration = 0.1;
    const PhDiagnostic result = phRenderMovie(settings);
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const auto &frame = codec->written.frames.back();
    ASSERT_EQ(frame.size(), size_t(kSize) * kSize * 8);
    EXPECT_NEAR(lightAt(frame, 10, 0), std::pow(0.5f, 2.2f), 0.004f);
    EXPECT_NEAR(lightAt(frame, 10, 1), 1.0f, 0.002f);
    EXPECT_NEAR(lightAt(frame, 10, 2), 0.0f, 0.001f);
    EXPECT_EQ(lightAt(frame, 50, 1), 0.0f);
  }
}

// A signal in half floats is the one in 8 bits, only finer; so is the mean of
// several pictures.
TEST_F(PhMovieRenderTest, ASignalMayBeAskedForInHalfFloats) {
  for (const int samples : {1, 4}) {
    if (samples > 1) {
      TearDown();
      SetUp();
    }
    settings.duration = 0.1;
    settings.alpha = true;
    settings.samples = samples;
    codec->halfFloats = true;
    canvasLayer->getComponent<PhCanvasLayerComponent>()->setBackgroundColor(
        PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    addBox(PhColor(1.0f, 0.5f, 0.0f, 1.0f), 0.5f);
    const PhDiagnostic result = phRenderMovie(settings);
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const auto &frame = codec->written.frames.back();
    ASSERT_EQ(frame.size(), size_t(kSize) * kSize * 8);
    EXPECT_NEAR(lightAt(frame, 10, 0), 0.5f, 0.004f) << samples;
    EXPECT_NEAR(lightAt(frame, 10, 1), 0.25f, 0.004f) << samples;
    EXPECT_NEAR(lightAt(frame, 10, 3), 0.5f, 0.004f) << samples;
    EXPECT_EQ(lightAt(frame, 50, 3), 0.0f) << samples;
  }
}

TEST_F(PhMovieRenderTest, WhatShowsNothingIsSeeThrough) {
  addBox(PhColor(1.0f, 0.5f, 0.0f, 1.0f), 0.5f);
  const auto folder = phTestFile("logo.png").parent_path() / "logo";
  settings.file = PhFilePath::toUtf8(folder / "logo.##.png");
  settings.duration = 0.1;
  settings.alpha = true;
  // The canvas's own background is opaque, which is said.
  PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Warning);
  EXPECT_NE(result.message.find("Nothing in it is see-through"),
            std::string::npos)
      << result.message;

  TearDown();
  SetUp();
  addBox(PhColor(1.0f, 0.5f, 0.0f, 1.0f), 0.5f);
  canvasLayer->getComponent<PhCanvasLayerComponent>()->setBackgroundColor(
      PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  settings.file = PhFilePath::toUtf8(folder / "logo.##.png");
  settings.duration = 0.1;
  settings.alpha = true;
  result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  PhImage image;
  ASSERT_TRUE(PhReadImage(PhFilePath::toUtf8(folder / "logo.02.png"), image));
  ASSERT_EQ(image.format(), PhPixelFormat::RGBA8);
  const uint8_t *box = image.data() + (size_t(kSize / 2) * kSize + 10) * 4;
  // The box's own colour, not darkened by how much of it there is.
  EXPECT_NEAR(box[0], 255, 1);
  EXPECT_NEAR(box[1], 128, 2);
  EXPECT_NEAR(box[3], 128, 1);
  const uint8_t *nothing = image.data() + (size_t(kSize / 2) * kSize + 50) * 4;
  EXPECT_EQ(nothing[3], 0);
}

TEST_F(PhMovieRenderTest, ACameraHasItsScenesBackgroundOrNone) {
  constexpr const char *kRoom = "scenes/room.scene";
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto room = std::make_shared<PhScene3d>();
  room->setClearColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  room->rootNode()
      ->addChild(std::make_unique<PhNode3d>("Eye"))
      ->addComponent(std::make_shared<PhCameraComponent3d>());
  ASSERT_TRUE(scenes.registerScene(kRoom, room));
  settings.scenes = {kRoom};
  settings.width = settings.height = kSize;
  settings.duration = 0.1;
  PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  ASSERT_FALSE(codec->written.frames.empty());
  // Past the tone curve, which it goes through with the rest.
  EXPECT_GT(codec->written.frames.back()[1], 200);
  EXPECT_LT(codec->written.frames.back()[0], 5);
  scenes.unregisterScene(kRoom);

  room.reset();
  TearDown();
  SetUp();
  room = std::make_shared<PhScene3d>();
  room->setClearColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  room->rootNode()
      ->addChild(std::make_unique<PhNode3d>("Eye"))
      ->addComponent(std::make_shared<PhCameraComponent3d>());
  auto &again = PhEngine::instance().getSubsystem<PhSceneServer>();
  ASSERT_TRUE(again.registerScene(kRoom, room));
  settings.scenes = {kRoom};
  settings.duration = 0.1;
  settings.alpha = true;
  codec->light = true;
  result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  ASSERT_FALSE(codec->written.frames.empty());
  EXPECT_EQ(lightAt(codec->written.frames.back(), 10, 1), 0.0f);
  EXPECT_EQ(lightAt(codec->written.frames.back(), 10, 3), 0.0f);
  again.unregisterScene(kRoom);
}

// One that fills the left half of every picture, and counts them.
struct Drawn {
  std::vector<int> seeds, rays, sizes;
  size_t things = 0;
  bool fails = false;
};
class HalfRenderer : public PhShotRenderer {
public:
  explicit HalfRenderer(Drawn &drawn) : _drawn(drawn) {}
  bool render(const PhSceneShot &shot, const PhShotQuality &quality,
              PhShotPicture &picture, std::map<std::string, int> &leftOut,
              std::string &error, const std::stop_token &) override {
    if (_drawn.fails) {
      error = "out of paint";
      return false;
    }
    _drawn.seeds.push_back(quality.seed);
    _drawn.rays.push_back(quality.rays);
    _drawn.sizes.push_back(shot.width);
    _drawn.things = shot.things.size();
    ++leftOut["moonlight"];
    picture.width = shot.width;
    picture.height = shot.height;
    for (int y = 0; y < shot.height; ++y)
      for (int x = 0; x < shot.width; ++x) {
        const bool isPainted = x < shot.width / 2;
        for (const float value :
             {isPainted && y < shot.height / 2 ? 0.5f : 0.0f, 0.0f, 0.0f,
              isPainted ? 1.0f : 0.0f})
          picture.pixels.push_back(value);
      }
    return true;
  }

private:
  Drawn &_drawn;
};
class HalfProvider : public PhShotRendererProvider {
public:
  explicit HalfProvider(Drawn &drawn) : _drawn(drawn) {}
  std::string name() const override { return "Half"; }
  std::unique_ptr<PhShotRenderer> create(std::string &) override {
    return std::make_unique<HalfRenderer>(_drawn);
  }

private:
  Drawn &_drawn;
};

TEST_F(PhMovieRenderTest, AnotherRendererMayDrawWhatCamerasSee) {
  constexpr const char *kRoom = "scenes/room.scene";
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  Drawn drawn;
  providers.add(std::make_shared<HalfProvider>(drawn));
  auto room = std::make_shared<PhScene3d>();
  room->setClearColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  auto *ball = room->rootNode()->addChild(std::make_unique<PhNode3d>("Ball"));
  auto shape = std::make_shared<PhMeshComponent3d>();
  shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 8, 8))));
  ball->addComponent(shape);
  ball->addComponent(std::make_shared<PhMeshRendererComponent3d>());
  auto *eye = room->rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  eye->transform().setPosition({0.0f, 0.0f, -3.0f});
  eye->addComponent(std::make_shared<PhCameraComponent3d>());
  ASSERT_TRUE(scenes.registerScene(kRoom, room));
  settings.scenes = {kRoom};
  settings.width = settings.height = kSize;
  settings.duration = 0.1;
  settings.samples = 2;
  settings.renderer = "Half";
  settings.quality.rays = 7;
  settings.alpha = true;
  codec->light = true;
  PhDiagnostic result = phRenderMovie(settings);
  // It is done, and says what is not as it was.
  EXPECT_EQ(result.severity, PhSeverity::Warning) << result.message;
  EXPECT_NE(result.message.find("Half did not draw as they are: moonlight"),
            std::string::npos)
      << result.message;
  ASSERT_EQ(codec->written.frames.size(), 3u);
  // Each of the frame's two pictures with a grain of its own.
  EXPECT_GE(drawn.seeds.size(), 6u);
  EXPECT_EQ(std::set<int>(drawn.seeds.begin(), drawn.seeds.end()).size(),
            drawn.seeds.size());
  EXPECT_EQ(drawn.rays.front(), 7);
  EXPECT_EQ(drawn.sizes.front(), kSize);
  EXPECT_EQ(drawn.things, 1u);
  const auto at = [&](int x, int y, int channel) {
    return lightAt(codec->written.frames.back(), (y - kSize / 2) * kSize + x,
                   channel);
  };
  EXPECT_GT(at(10, 10, 0), 0.2f);
  EXPECT_LT(at(10, 50, 0), 0.01f); // its rows are from the top
  EXPECT_NEAR(at(10, 10, 3), 1.0f, 0.01f);
  EXPECT_NEAR(at(50, 10, 3), 0.0f, 0.01f);

  drawn.fails = true;
  result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Error);
  EXPECT_NE(result.message.find("Half: out of paint"), std::string::npos)
      << result.message;
  settings.renderer = "Nobody";
  result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Error);
  EXPECT_NE(result.message.find("no renderer 'Nobody' (there is "),
            std::string::npos)
      << result.message;
  providers.remove(PhShotRendererProvider::kKind, "Half");
  scenes.unregisterScene(kRoom);
}

double linearOf(uint8_t value) { return std::pow(value / 255.0, 2.2); }

// Each frame the mean of several: they are spread over the time its shutter is
// open, and the sound is as it was.
TEST_F(PhMovieRenderTest, SeveralPicturesAFrameAreWithinItsShutter) {
  settings.samples = 4;
  settings.shutterAngle = 90.0;
  settings.duration = 0.5;
  addClick(0.25)->setPlayOnStart(true);
  std::vector<double> moments;
  watcher->also = [&] { moments.push_back(PhShowClock::now() * 1e-9); };
  EXPECT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
  const Written &written = codec->written;
  ASSERT_EQ(written.frames.size(), 15u);
  EXPECT_EQ(written.sound.size() / written.format.channels,
            size_t(written.format.sampleRate / 2));
  EXPECT_NEAR(clickAt(), 0.25, 1.0 / 30.0);
  // The first frame is a frame after the beginning, as it is with one each.
  ASSERT_EQ(moments.size(), 60u);
  const auto momentOf = [](size_t i) {
    return (1.0 + double(i / 4) + double(i % 4) / 16.0) / 30.0;
  };
  for (size_t i = 0; i < moments.size(); ++i) {
    EXPECT_NEAR(moments[i], momentOf(i), 1e-6) << i;
    // As the last picture was drawn.
    EXPECT_NEAR(watcher->content[i], i > 0 ? momentOf(i - 1) : 0.0, 1e-6) << i;
  }
  EXPECT_FALSE(PhPictureSample::current().has_value());
}

// What crosses the picture is there for as much of the time as it takes, by its
// light and not by its signal; and where nothing else is, as much of it is
// see-through, in its own colour.
TEST_F(PhMovieRenderTest, WhatMovesIsBlurredByTheShutter) {
  for (const bool seeThrough : {false, true}) {
    SCOPED_TRACE(seeThrough);
    if (seeThrough) {
      TearDown();
      SetUp();
      canvasLayer->getComponent<PhCanvasLayerComponent>()->setBackgroundColor(
          PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    }
    PhLayer *box = addBox(PhColor(1.0f, 0.5f, 0.0f, 1.0f), 1.0f);
    // Its right side goes 16 pixels a frame, from the middle on.
    watcher->also = [box] {
      const double frames = PhShowClock::now() * 1e-9 * 30.0 - 1.0;
      box->setPosition({float(-kSize / 4 + frames * 16.0), 0.0f});
    };
    settings.samples = 16;
    settings.shutterAngle = 180.0;
    settings.duration = 1.0 / 30.0;
    settings.alpha = seeThrough;
    EXPECT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
    ASSERT_EQ(codec->written.frames.size(), 1u);
    const uint8_t *row =
        codec->written.frames[0].data() + size_t(kSize / 2) * kSize * 4;
    EXPECT_NEAR(row[(kSize / 2 - 2) * 4], 255, 1);
    EXPECT_LE(row[(kSize / 2 + 9) * 4], 1);
    // Eight pixels it is over, the first almost all of the time.
    for (int i = 0; i < 8; ++i) {
      const uint8_t *pixel = row + (kSize / 2 + i) * 4;
      const double there = 1.0 - (i + 0.5) / 8.0;
      if (!seeThrough) {
        EXPECT_NEAR(linearOf(pixel[0]), there, 0.08) << i;
        continue;
      }
      EXPECT_NEAR(pixel[3] / 255.0, there, 0.08) << i;
      if (pixel[3] > 40) {
        EXPECT_NEAR(double(pixel[0]) / pixel[3], 1.0, 0.03) << i;
        EXPECT_NEAR(double(pixel[1]) / pixel[3], 0.5, 0.03) << i;
      }
    }
  }
}

// A slow falloff has no bands in a movie of 8 bits, neither in one picture a
// frame nor in the mean of several, and what stands still is the same in both.
TEST_F(PhMovieRenderTest, ASlowFalloffHasNoBands) {
  auto *layer = canvasLayer->addChild(std::make_unique<PhLayer>("Falloff"));
  layer->setSize({float(kSize) * 2, float(kSize) * 2});
  auto shape = std::make_shared<PhShapeLayerComponent>();
  shape->setFill(PhShapeLayerComponent::Fill::Linear);
  shape->setFillGradient(
      PhGradient({{0.0f, PhColor(0.10f, 0.10f, 0.10f, 1.0f)},
                  {1.0f, PhColor(0.13f, 0.13f, 0.13f, 1.0f)}}));
  layer->addComponent(shape);
  layer->addComponent(std::make_shared<PhRendererLayerComponent>());
  int drawn = 0;
  float fade = 0.0f; // from one picture to the next
  watcher->also = [&] { layer->setOpacity(1.0f - float(drawn++) * fade); };
  settings.shutterAngle = 180.0;
  settings.duration = 1.0 / 30.0;
  std::vector<uint8_t> still;
  using enum PhSceneColorMode;
  for (const auto &[mode, samples, step] : {std::tuple{Hdr, 1, 0.0f},
                                            {Hdr, 8, 0.0f},
                                            {Hdr, 8, 0.05f},
                                            {Sdr, 1, 0.0f},
                                            {Sdr, 8, 0.0f},
                                            {Sdr, 8, 0.05f},
                                            {Sdr8, 1, 0.0f},
                                            {Sdr8, 8, 0.0f}}) {
    SCOPED_TRACE(
        std::format("mode {}, {} samples, fade {}", int(mode), samples, step));
    scene->setColorMode(mode);
    settings.samples = samples;
    fade = step;
    std::vector<uint8_t> eight, fine;
    for (const bool halfFloats : {false, true}) {
      drawn = 0;
      codec->halfFloats = halfFloats;
      ASSERT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
      ASSERT_EQ(codec->written.frames.size(), 1u);
      (halfFloats ? fine : eight) = codec->written.frames[0];
    }
    constexpr int kBlock = 16;
    double most = 0.0, least = 255.0, highest = 0.0;
    for (int left = 0; left < kSize; left += kBlock) {
      double sum = 0.0, wanted = 0.0, drawnThere = 0.0;
      for (int y = 0; y < kBlock; ++y)
        for (int x = left; x < left + kBlock; ++x) {
          const size_t at = (size_t(kSize) * (y + 24) + x) * 4 + 1;
          uint16_t bits = 0;
          std::memcpy(&bits, fine.data() + at * 2, 2);
          sum += eight[at];
          wanted += 255.0 * float(Eigen::numext::bit_cast<Eigen::half>(bits));
          // The layer is twice as wide as the canvas, about the same middle.
          const double along = 0.25 + (x + 0.5) / (2.0 * kSize);
          drawnThere += 255.0 * (0.10 + 0.03 * along);
        }
      if (step == 0.0f)
        EXPECT_NEAR(sum / (kBlock * kBlock), drawnThere / (kBlock * kBlock),
                    0.2);
      most = std::max(most, std::abs(sum - wanted) / (kBlock * kBlock));
      least = std::min(least, wanted / (kBlock * kBlock));
      highest = std::max(highest, wanted / (kBlock * kBlock));
    }
    EXPECT_GT(highest - least, 1.0) << "there is no falloff";
    EXPECT_LE(most, 0.06);
    if (samples == 1)
      still = eight;
    else if (step == 0.0f)
      EXPECT_EQ(eight, still);
  }
}

// A 3D camera's edges are as those of a picture many times as large, made
// small.
TEST_F(PhMovieRenderTest, TheEdgesACameraSeesAreSmooth) {
  constexpr const char *kRoom = "scenes/room.scene";
  constexpr int kLarger = 8;
  std::vector<uint8_t> frames[3];
  for (int as = 0; as < 3; ++as) {
    if (as > 0) {
      TearDown();
      SetUp();
    }
    auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
    auto room = std::make_shared<PhScene3d>();
    room->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = room->rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 0.0f, -4.0f});
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto *box = room->rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(1.5f, 1.5f, 0.1f))));
    box->addComponent(shape);
    auto look = std::make_shared<PhMeshRendererComponent3d>();
    auto white = std::make_shared<PhUnlitMaterial3dResource>();
    white->setBaseColor(PhColor(0.6f, 0.6f, 0.6f, 1.0f));
    look->setMaterialAt(0, white);
    box->addComponent(look);
    box->setEulerAngles({0.0f, 0.0f, 17.0f});
    ASSERT_TRUE(scenes.registerScene(kRoom, room));
    settings.scenes = {kRoom};
    settings.width = settings.height = as == 2 ? kSize * kLarger : kSize;
    settings.samples = as == 1 ? 32 : 1;
    settings.shutterAngle = 0.0;
    settings.duration = 0.05;
    EXPECT_EQ(phRenderMovie(settings).severity, PhSeverity::Ok);
    ASSERT_FALSE(codec->written.frames.empty());
    frames[as] = codec->written.frames.back();
    scenes.unregisterScene(kRoom);
  }
  double once = 0.0, several = 0.0, brightest = 0.0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      double expected = 0.0;
      for (int j = 0; j < kLarger; ++j)
        for (int i = 0; i < kLarger; ++i)
          expected +=
              linearOf(frames[2][((size_t(y) * kLarger + j) * kSize * kLarger +
                                  size_t(x) * kLarger + i) *
                                 4]);
      expected /= kLarger * kLarger;
      const size_t at = (size_t(y) * kSize + x) * 4;
      brightest = std::max(brightest, expected);
      once = std::max(once, std::abs(linearOf(frames[0][at]) - expected));
      several = std::max(several, std::abs(linearOf(frames[1][at]) - expected));
    }
  ASSERT_GT(brightest, 0.05);
  EXPECT_GT(once / brightest, 0.35) << "there was nothing to smooth";
  EXPECT_LT(several / brightest, 0.08);
}

// Does as it is told in each step.
class Mover : public PhComponent3d {
public:
  std::function<void()> move;

protected:
  void onUpdate(double) override { move(); }
};

// Where things are, how they move and which way they face, as the camera and
// the things themselves say.
TEST_F(PhMovieRenderTest, APictureHoldsMoreThanItsColours) {
  constexpr const char *kRoom = "scenes/room.scene";
  constexpr double kSpeed = 0.9; // metres a second
  bool isFirst = true;
  for (const bool cameraMoves : {false, true})
    for (const int samples : {1, 4}) {
      SCOPED_TRACE(std::format("camera {} samples {}", cameraMoves, samples));
      if (!std::exchange(isFirst, false)) {
        TearDown();
        SetUp();
      }
      auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
      auto room = std::make_shared<PhScene3d>();
      auto *eye = room->rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
      auto camera = std::make_shared<PhCameraComponent3d>();
      eye->addComponent(camera);
      eye->transform().setPosition({0.0f, 0.0f, -4.0f});
      eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
      PhNode3d *boxes[2];
      for (int i = 0; i < 2; ++i) {
        boxes[i] =
            room->rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
        auto shape = std::make_shared<PhMeshComponent3d>();
        shape->setMesh(
            PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
                PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 0.1f))));
        boxes[i]->addComponent(shape);
        auto look = std::make_shared<PhMeshRendererComponent3d>();
        // One tells its normal; of the other only its shape does.
        if (i == 0)
          look->setMaterialAt(0, std::make_shared<PhPbrMaterial3dResource>());
        else
          look->setMaterialAt(0, std::make_shared<PhUnlitMaterial3dResource>());
        boxes[i]->addComponent(look);
        boxes[i]->setEulerAngles({15.0f, 25.0f, 0.0f});
      }
      std::vector<double> steps;
      const auto place = [&](double time) {
        const auto along = float(kSpeed * time);
        boxes[0]->transform().setPosition({-0.9f, 0.0f, 0.0f});
        boxes[1]->transform().setPosition(
            {0.9f, cameraMoves ? 0.0f : along, 0.5f});
        if (cameraMoves)
          eye->transform().setPosition({along, 0.0f, -4.0f});
      };
      auto mover = std::make_shared<Mover>();
      mover->move = [&] {
        steps.push_back(PhShowClock::now() * 1e-9);
        place(steps.back());
      };
      room->rootNode()->addComponent(mover);
      ASSERT_TRUE(scenes.registerScene(kRoom, room));
      settings.scenes = {kRoom};
      settings.width = settings.height = kSize;
      settings.samples = samples;
      settings.shutterAngle = 180.0;
      settings.start = 0.1;
      settings.duration = 0.1;
      settings.passes = true;
      codec->isDeep = true;
      const PhDiagnostic result = phRenderMovie(settings);
      ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
      const Written &written = codec->written;
      ASSERT_EQ(written.distances.size(), size_t(kSize) * kSize * 4);

      // Where a point of a box's front is in the picture at a time.
      struct Seen {
        double x, y, metres;
      };
      const auto seenAt = [&](int box, double time) {
        place(time);
        const Eigen::Vector4d point =
            boxes[box]->worldMatrix().toEigen().cast<double>() *
            Eigen::Vector4d(0.0, 0.0, -0.05, 1.0);
        const Eigen::Vector4d at =
            camera->getViewProjectionMatrix(1.0f).toEigen().cast<double>() *
            point;
        return Seen{(at.x() / at.w() * 0.5 + 0.5) * kSize,
                    (0.5 - at.y() / at.w() * 0.5) * kSize, point.z() + 4.0};
      };
      const double moment = steps.at(steps.size() - samples + samples / 2);
      for (int box = 0; box < 2; ++box) {
        SCOPED_TRACE(box);
        const Seen now = seenAt(box, moment);
        const Seen was = seenAt(box, moment - 1.0 / 30.0);
        ASSERT_GT(std::hypot(now.x - was.x, now.y - was.y),
                  box == 0 && !cameraMoves ? -1.0 : 0.2);
        const size_t pixel = (size_t(now.y) * kSize + size_t(now.x)) * 4;
        const float *distances = written.distances.data() + pixel;
        EXPECT_NEAR(distances[0], now.metres, 0.06);
        EXPECT_NEAR(distances[1], was.x - now.x, 0.03);
        EXPECT_NEAR(distances[2], now.y - was.y, 0.03);
        const Eigen::Vector3f faces =
            boxes[box]->worldMatrix().toEigen().block<3, 1>(0, 2) * -1.0f;
        for (int axis = 0; axis < 3; ++axis)
          EXPECT_NEAR(phHalfToFloat(written.normals[pixel + axis]), faces[axis],
                      0.02)
              << axis;
      }
      // Nothing is far off, and faces no way.
      EXPECT_EQ(written.distances[0], PhMoviePasses::Far);
      EXPECT_EQ(written.normals[0], 0);
      scenes.unregisterScene(kRoom);
    }
}

// Hides what is behind it, and has no depth to tell it by.
class Curtain : public PhMeshRendererComponent3d {
public:
  void renderDepth3d(const PhDepthRender3dContext &) override {}
};

// Each thing gives light of its own, all of one channel, on black: how much of
// it there is at a point is the share the thing has there. With holes, moving,
// of many copies, behind others, and beside more things than a byte counts.
TEST_F(PhMovieRenderTest, EachThingHasItsShareOfAPoint) {
  constexpr const char *kRoom = "scenes/room.scene";
  bool isFirst = true;
  for (const int samples : {1, 16})
    for (const int others : {0, 300}) {
      SCOPED_TRACE(std::format("samples {} others {}", samples, others));
      if (!std::exchange(isFirst, false)) {
        TearDown();
        SetUp();
      }
      auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
      auto room = std::make_shared<PhScene3d>();
      room->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
      const auto add = [&](const std::string &name, const PhVector3f &at) {
        auto *node =
            room->rootNode()->addChild(std::make_unique<PhNode3d>(name));
        node->transform().setPosition(at);
        return node;
      };
      for (int i = 0; i < others; ++i)
        add(std::format("Other {}", i), {})
            ->addComponent(std::make_shared<PhMeshComponent3d>());
      auto *eye = add("Eye", {0.0f, 0.0f, -4.0f});
      auto camera = std::make_shared<PhCameraComponent3d>();
      camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
      eye->addComponent(camera);
      eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));

      const auto box = [](float size) {
        return PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
            PhPrimitiveMesh3d::makeBoxGeometry(size, size, 0.1f)));
      };
      const auto light = [](const PhColor &color) {
        auto look = std::make_shared<PhUnlitMaterial3dResource>();
        look->setBaseColor(color);
        return look;
      };
      const auto show = [&](PhNode3d *node, float size, auto look,
                            std::shared_ptr<PhMeshRendererComponent3d> by) {
        auto shape = std::make_shared<PhMeshComponent3d>();
        shape->setMesh(box(size));
        node->addComponent(shape);
        by->setMaterialAt(0, look);
        node->addComponent(by);
      };
      const auto renderer = [] {
        return std::make_shared<PhMeshRendererComponent3d>();
      };
      // Two of one name: one with holes, one that moves.
      auto image = std::make_shared<PhImage>(8, 8, PhImage::Format::RGBA8);
      for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
          image->setPixel(x, y,
                          PhColor(1.0f, 1.0f, 1.0f, (x + y) % 2 ? 1.0f : 0.0f));
      auto texture = std::make_shared<PhImageTextureResource>();
      texture->setImage(image);
      // Wholly there or not at all.
      texture->setMinFilter(PhTextureFilter::Nearest);
      texture->setMagFilter(PhTextureFilter::Nearest);
      texture->prepareGpuResources();
      auto holes = light(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
      holes->setBaseColorMap(PhRef<PhTextureResource>(texture));
      holes->setAlphaCutoff(0.5f);
      auto *net = add("Red", {-0.8f, 0.7f, -0.3f});
      net->setEulerAngles({0.0f, 0.0f, 17.0f});
      show(net, 1.2f, holes, renderer());
      auto *mover = add("Red", {});
      mover->setEulerAngles({0.0f, 0.0f, 31.0f});
      show(mover, 0.7f, light(PhColor(1.0f, 0.0f, 0.0f, 1.0f)), renderer());
      auto moves = std::make_shared<Mover>();
      moves->move = [&] {
        mover->transform().setPosition(
            {float(PhShowClock::now() * 1e-9) * 3.0f, -0.8f, 0.2f});
      };
      room->rootNode()->addComponent(moves);
      auto *many = add("Green", {0.3f, 0.2f, 0.4f});
      auto copies = std::make_shared<PhMeshCopiesComponent3d>();
      copies->setMesh(box(0.5f));
      copies->setMaterials({light(PhColor(0.0f, 1.0f, 0.0f, 1.0f))});
      many->addComponent(copies);
      show(add("Curtain", {0.7f, -0.2f, -0.6f}), 0.6f,
           light(PhColor(0.0f, 0.0f, 1.0f, 1.0f)), std::make_shared<Curtain>());

      ASSERT_TRUE(scenes.registerScene(kRoom, room));
      settings.scenes = {kRoom};
      settings.width = settings.height = kSize;
      settings.samples = samples;
      settings.shutterAngle = 180.0;
      settings.duration = 0.1;
      settings.passes = true;
      codec->isDeep = codec->light = true;
      const PhDiagnostic result = phRenderMovie(settings);
      ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
      const Written &written = codec->written;
      ASSERT_EQ(written.samples, samples);
      ASSERT_EQ(written.shares.size(),
                size_t(kSize) * kSize * PhMoviePasses::MostThings);
      // Only what is seen has a name.
      auto names = written.names;
      std::ranges::sort(names);
      EXPECT_EQ(names, (std::vector<std::string>{"Green", "Red"}));

      const auto *halves =
          reinterpret_cast<const uint16_t *>(written.frames.back().data());
      // What the view makes of all the light there is (its tone mapping).
      double whole = 0.0;
      for (size_t i = 0; i < size_t(kSize) * kSize; ++i)
        whole = std::max(whole, double(phHalfToFloat(halves[i * 4])));
      EXPECT_NEAR(whole, 0.80, 0.01);
      int seen[3] = {}, partly = 0;
      double worst = 0.0;
      for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
        const auto *shares = &written.shares[i * PhMoviePasses::MostThings];
        double there[2] = {};
        for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
          const auto [thing, count] = shares[rank];
          EXPECT_EQ(thing == 0, count == 0);
          if (rank > 0)
            EXPECT_LE(count, shares[rank - 1].samples);
          if (thing != 0)
            there[written.names.at(thing - 1) == "Green"] +=
                double(count) / samples;
        }
        for (int channel = 0; channel < 2; ++channel) {
          const double light = phHalfToFloat(halves[i * 4 + channel]) / whole;
          worst = std::max(worst, std::abs(light - there[channel]));
          seen[channel] += there[channel] == 1.0;
          partly += there[channel] > 0.0 && there[channel] < 1.0;
        }
        seen[2] += phHalfToFloat(halves[i * 4 + 2]) > 0.9 * whole;
      }
      for (const int points : seen)
        EXPECT_GT(points, 50);
      if (samples > 1)
        EXPECT_GT(partly, 300);
      EXPECT_LT(worst, 0.01);
      scenes.unregisterScene(kRoom);
    }
}

// Points are a thing as well, each as big as it is in the picture: in pixels,
// round, in metres, as cubes; behind another, and in front of it.
TEST_F(PhMovieRenderTest, ACloudOfPointsIsAThing) {
  constexpr const char *kRoom = "scenes/room.scene";
  bool isFirst = true;
  for (const int samples : {1, 16}) {
    SCOPED_TRACE(samples);
    if (!std::exchange(isFirst, false)) {
      TearDown();
      SetUp();
    }
    auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
    auto room = std::make_shared<PhScene3d>();
    room->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    const auto add = [&](const std::string &name, const PhVector3f &at) {
      auto *node = room->rootNode()->createChild(name);
      node->transform().setPosition(at);
      return node;
    };
    auto *eye = add("Eye", {0.0f, 0.0f, -4.0f});
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    eye->addComponent(camera);
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));

    const auto cloud = [&](const std::string &name, const PhVector3f &at,
                           PhPointShape shape, PhPointSizeUnit unit, float size,
                           const PhColor &color) {
      std::vector<PhPointCloud::Point> points;
      for (int i = 0; i < 9; ++i)
        points.push_back(
            {PhVector3f(float(i % 3 - 1) * 0.43f, float(i / 3 - 1) * 0.41f,
                        float(i) * 0.02f),
             PhColor::White, 0});
      PhPointCloud all;
      all.setPoints(points);
      auto resource = std::make_shared<PhPointCloudResource>();
      resource->setPointCloud(std::move(all));
      auto by = std::make_shared<PhPointCloudRendererComponent3d>();
      by->setPointCloud(resource);
      by->setColorMode(PhPointCloudColorMode::Constant);
      by->setConstantColor(color);
      by->setPointShape(shape);
      by->setSizeUnit(unit);
      by->setPointSize(size);
      add(name, at)->addComponent(by);
    };
    const PhColor red(1.0f, 0.0f, 0.0f, 1.0f), green(0.0f, 1.0f, 0.0f, 1.0f);
    cloud("Red", {-0.7f, 0.5f, 0.0f}, PhPointShape::Round,
          PhPointSizeUnit::Pixels, 7.0f, red);
    cloud("Green", {-0.6f, 0.4f, 0.3f}, PhPointShape::Square,
          PhPointSizeUnit::Metres, 0.25f, green);
    cloud("Red", {0.6f, -0.5f, 0.0f}, PhPointShape::Round,
          PhPointSizeUnit::Metres, 0.3f, red);
    // Between the points of the last one: before some, behind others.
    auto *wall = add("Green", {0.6f, -0.5f, 0.09f});
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(1.1f, 1.1f, 0.01f))));
    wall->addComponent(shape);
    auto look = std::make_shared<PhUnlitMaterial3dResource>();
    look->setBaseColor(green);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, look);
    wall->addComponent(renderer);
    cloud("Cubes", {0.7f, 0.8f, 0.0f}, PhPointShape::Cube,
          PhPointSizeUnit::Pixels, 0.3f, PhColor(0.0f, 0.0f, 1.0f, 1.0f));

    ASSERT_TRUE(scenes.registerScene(kRoom, room));
    settings.scenes = {kRoom};
    settings.width = settings.height = kSize;
    settings.samples = samples;
    settings.duration = 0.1;
    settings.passes = true;
    codec->isDeep = codec->light = true;
    const PhDiagnostic result = phRenderMovie(settings);
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const Written &written = codec->written;
    auto names = written.names;
    std::ranges::sort(names);
    ASSERT_EQ(names, (std::vector<std::string>{"Cubes", "Green", "Red"}));
    const auto *halves =
        reinterpret_cast<const uint16_t *>(written.frames.back().data());
    double whole = 0.0;
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i)
      whole = std::max(whole, double(phHalfToFloat(halves[i * 4])));
    int seen[3] = {};
    double worst = 0.0;
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
      double there[3] = {}; // red, green, cubes
      for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
        const auto [thing, count] =
            written.shares[i * PhMoviePasses::MostThings + rank];
        if (thing == 0)
          continue;
        const std::string &name = written.names.at(thing - 1);
        there[name == "Red"     ? 0
              : name == "Green" ? 1
                                : 2] += double(count) / samples;
      }
      for (int channel = 0; channel < 2; ++channel)
        worst = std::max(
            worst, std::abs(phHalfToFloat(halves[i * 4 + channel]) / whole -
                            there[channel]));
      // The sides of a cube are not as bright as each other.
      EXPECT_EQ(there[2] > 0.0, phHalfToFloat(halves[i * 4 + 2]) > 0.0f) << i;
      for (int which = 0; which < 3; ++which)
        seen[which] += there[which] == 1.0;
    }
    for (const int points : seen)
      EXPECT_GT(points, 50);
    EXPECT_LT(worst, 0.01);
    scenes.unregisterScene(kRoom);
  }
}

// What is seen through has as much of a point as it covers of the picture, many
// over each other as well, and what is behind it has the rest.
TEST_F(PhMovieRenderTest, WhatIsSeenThroughHasItsShare) {
  constexpr const char *kRoom = "scenes/room.scene";
  bool isFirst = true;
  for (const int samples : {1, 16, 64}) {
    SCOPED_TRACE(samples);
    if (!std::exchange(isFirst, false)) {
      TearDown();
      SetUp();
    }
    auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
    auto room = std::make_shared<PhScene3d>();
    room->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    const auto add = [&](const std::string &name, const PhVector3f &at) {
      auto *node = room->rootNode()->createChild(name);
      node->transform().setPosition(at);
      return node;
    };
    auto *eye = add("Eye", {0.0f, 0.0f, -4.0f});
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    // Its light as it is, for the share to be read off it.
    auto air = std::make_shared<PhEnvironmentComponent3d>();
    auto dark = std::make_shared<PhImage>(4, 2, PhImage::Format::RGBA8);
    dark->fill(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto sky = std::make_shared<PhImageTextureResource>();
    sky->setImage(dark);
    air->setTexture(PhRef<PhTextureResource>(sky));
    air->setShowBackground(false);
    air->setToneMapping(PhToneMapping::None);
    eye->addComponent(air);
    eye->addComponent(camera);
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));

    // Many thin ones, some before the wall and some behind it.
    PhGaussianSplats many;
    for (int i = 0; i < 60; ++i) {
      PhGaussianSplat splat;
      splat.position = {float(i % 5 - 2) * 0.25f, float(i / 5 % 4 - 2) * 0.2f,
                        float(i / 20 - 1) * 0.3f};
      splat.scale = {0.2f, 0.1f, 0.15f};
      splat.color = PhColor(1.0f, 0.0f, 0.0f, 0.1f + 0.01f * float(i % 7));
      many.splats.push_back(splat);
    }
    auto splats = std::make_shared<PhGaussianSplatResource>();
    splats->setSplats(std::move(many));
    auto shown = std::make_shared<PhGaussianSplatRendererComponent3d>();
    shown->setSplats(PhRef<PhGaussianSplatResource>(splats));
    add("Splats", {-0.7f, 0.5f, 0.0f})->addComponent(shown);

    // The one covers, the other adds its light.
    for (const bool adds : {false, true}) {
      std::vector<PhPointCloud::Point> points;
      for (int i = 0; i < 12; ++i)
        points.push_back({PhVector3f(float(i % 4) * 0.4f, float(i / 4) * 0.25f,
                                     float(i % 3) * 0.05f),
                          PhColor::White, 0});
      PhPointCloud all;
      all.setPoints(points);
      auto resource = std::make_shared<PhPointCloudResource>();
      resource->setPointCloud(std::move(all));
      auto by = std::make_shared<PhPointCloudRendererComponent3d>();
      by->setPointCloud(resource);
      by->setColorMode(PhPointCloudColorMode::Constant);
      by->setConstantColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
      auto lines = std::make_shared<PhPointLinksComponent3d>();
      lines->setDistance(1.2f);
      lines->setWidth(0.1f);
      lines->setSourceColor(false);
      lines->setColor(PhColor(0.0f, 1.0f, 0.0f, adds ? 0.3f : 0.8f));
      lines->setBlend(adds ? PhParticleBlend::Additive
                           : PhParticleBlend::Alpha);
      // Lines that add up over each other go beyond what one covers.
      if (adds)
        lines->setMost(1);
      auto *node =
          add("Lines", {adds ? 0.1f : -0.4f, adds ? -0.6f : -1.3f, 0.0f});
      node->addComponent(by);
      node->addComponent(lines);
    }

    auto *wall = add("Wall", {-0.4f, 0.5f, 0.15f});
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(0.8f, 1.6f, 0.01f))));
    wall->addComponent(shape);
    auto look = std::make_shared<PhUnlitMaterial3dResource>();
    look->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, look);
    wall->addComponent(renderer);

    ASSERT_TRUE(scenes.registerScene(kRoom, room));
    settings.scenes = {kRoom};
    settings.width = settings.height = kSize;
    settings.samples = samples;
    settings.duration = 0.1;
    settings.passes = true;
    codec->isDeep = codec->light = true;
    const PhDiagnostic result = phRenderMovie(settings);
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const Written &written = codec->written;
    auto names = written.names;
    std::ranges::sort(names);
    ASSERT_EQ(names, (std::vector<std::string>{"Lines", "Splats", "Wall"}));
    const auto *halves =
        reinterpret_cast<const uint16_t *>(written.frames.back().data());
    double whole = 0.0;
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i)
      whole = std::max(whole, double(phHalfToFloat(halves[i * 4 + 2])));
    double sum[3] = {}, squares[3] = {}, covered[3] = {};
    int parts[3] = {}; // points that are seen through in part
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
      double there[3] = {}; // splats, lines, wall
      for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
        const auto [thing, count] =
            written.shares[i * PhMoviePasses::MostThings + rank];
        if (thing == 0)
          continue;
        const std::string &name = written.names.at(thing - 1);
        there[name == "Splats"  ? 0
              : name == "Lines" ? 1
                                : 2] += double(count) / samples;
      }
      for (int which = 0; which < 3; ++which) {
        const double seen = phHalfToFloat(halves[i * 4 + which]) / whole;
        const double off = there[which] - seen;
        sum[which] += off;
        squares[which] += off * off;
        covered[which] += seen;
        parts[which] += seen > 0.05 && seen < 0.95;
      }
    }
    for (int which = 0; which < 3; ++which) {
      SCOPED_TRACE(which);
      EXPECT_GT(parts[which], 100);
      // One picture has all of a point or nothing. The more there are, the
      // nearer; and never is there more or less of it on the whole.
      const double most = samples == 1 ? 1.0 : samples == 16 ? 0.1 : 0.045;
      EXPECT_LT(std::sqrt(squares[which] / parts[which]), most);
      if (samples > 1)
        EXPECT_LT(std::abs(sum[which]), 0.04 * covered[which]);
    }
    scenes.unregisterScene(kRoom);
  }
}

// So have particles, smoke and surfaces that let what is behind them through,
// each in a colour of its own here.
TEST_F(PhMovieRenderTest, ParticlesSmokeAndGlassHaveTheirShare) {
  constexpr const char *kRoom = "scenes/room.scene";
  bool isFirst = true;
  // The second time with more to the particles, and the panes as copies.
  for (const auto [samples, isMore] :
       {std::pair(16, false), {64, false}, {64, true}}) {
    SCOPED_TRACE(std::format("samples {} more {}", samples, isMore));
    if (!std::exchange(isFirst, false)) {
      TearDown();
      SetUp();
    }
    auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
    auto room = std::make_shared<PhScene3d>();
    room->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    const auto add = [&](const std::string &name, const PhVector3f &at) {
      auto *node = room->rootNode()->createChild(name);
      node->transform().setPosition(at);
      return node;
    };
    // Even light from all round, and no lamp: without one there would be one.
    auto *eye = add("Eye", {0.0f, 0.0f, -4.0f});
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    auto air = std::make_shared<PhEnvironmentComponent3d>();
    auto light = std::make_shared<PhImage>(4, 2, PhImage::Format::RGBA8);
    light->fill(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto sky = std::make_shared<PhImageTextureResource>();
    sky->setImage(light);
    air->setTexture(PhRef<PhTextureResource>(sky));
    air->setShowBackground(false);
    air->setToneMapping(PhToneMapping::None);
    eye->addComponent(air);
    eye->addComponent(camera);
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto night = std::make_shared<PhLightComponent3d>();
    night->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    add("Night", {0.0f, 0.0f, -3.0f})->addComponent(night);

    const auto show = [&](const std::string &name, const PhVector3f &at,
                          const PhVector3f &size,
                          std::shared_ptr<PhMaterial3dResource> look) {
      auto *node = add(name, at);
      auto shape = std::make_shared<PhMeshComponent3d>();
      shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()))));
      node->addComponent(shape);
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, std::move(look));
      node->addComponent(renderer);
      return node;
    };
    const auto glass = [&](float opacity, bool isOneSided) {
      auto look = std::make_shared<PhUnlitMaterial3dResource>();
      look->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, opacity));
      look->setTransparent(true);
      look->setDoubleSided(!isOneSided);
      return look;
    };
    // What is seen through is drawn in the order it is in the scene, so it is
    // in it from the back. A pane that a picture makes more of from one side to
    // the other:
    auto ramp = std::make_shared<PhImage>(64, 4, PhImage::Format::RGBA8);
    for (int i = 0; i < 64 * 4; ++i) {
      std::fill_n(ramp->data() + i * 4, 3, uint8_t(255));
      ramp->data()[i * 4 + 3] = static_cast<uint8_t>(i % 64 * 4);
    }
    auto picture = std::make_shared<PhImageTextureResource>();
    picture->setImage(ramp);
    auto fading = glass(1.0f, true);
    fading->setBaseColorMap(PhRef<PhTextureResource>(picture));
    show("Glass", {-0.8f, 0.6f, 0.9f}, {1.0f, 0.6f, 0.02f}, fading);
    // It gives no light, and hides what is behind it.
    auto dark = std::make_shared<PhUnlitMaterial3dResource>();
    dark->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    // What is soft fades out before it.
    if (isMore)
      show("Wall", {-0.8f, 0.0f, 0.1f}, {0.8f, 2.4f, 0.02f}, dark);
    // Many that stay where they are: pictures, and a band through them.
    for (const bool isBand : {false, true}) {
      PhParticleSettings settings;
      settings.rate = 0.0f;
      settings.burst = isBand ? 6 : 60;
      settings.lifetime = {100.0f, 100.0f};
      settings.shape = PhParticleShape::Box;
      settings.shapeSize = {0.7f, 0.7f, 0.4f};
      settings.speed = {0.0f, 0.0f};
      settings.size = {0.2f, 0.4f};
      settings.facing =
          isBand ? PhParticleFacing::Ribbon : PhParticleFacing::Billboard;
      settings.blend = PhParticleBlend::Alpha;
      settings.color = PhColor(1.0f, 0.0f, 0.0f, 0.2f);
      settings.colorTo = PhColor(1.0f, 0.0f, 0.0f, 0.6f);
      settings.colorOverLife =
          PhGradient{{{0.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                      {1.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)}}};
      auto kind = std::make_shared<PhParticleResource>();
      if (isMore) {
        settings.softness = 0.3f;
        settings.linkDistance = isBand ? 0.0f : 0.3f;
        settings.linkWidth = 0.05f;
        settings.trail = isBand ? 0.0f : 0.3f;
        settings.speed =
            isBand ? PhVector2f(0.0f, 0.0f) : PhVector2f(0.5f, 1.0f);
        kind->setTexture(PhRef<PhTextureResource>(picture));
      }
      kind->setSettings(settings);
      auto many = std::make_shared<PhParticleComponent3d>();
      many->setParticles(PhRef<PhParticleResource>(kind));
      add("Dust", {-0.8f, isBand ? -0.7f : 0.7f, 0.0f})->addComponent(many);
    }

    auto smoke = std::make_shared<PhVolumeFieldComponent3d>();
    smoke->change(&PhVolumeSolver::Settings::size, PhVector3f(1.2f, 1.2f, 1.2f),
                  "size");
    smoke->setTint(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
    smoke->setOpacity(2.0f);
    add("Smoke", {0.8f, 0.7f, 0.0f})->addComponent(smoke);
    auto source = std::make_shared<PhFieldEmitterComponent3d>();
    source->setShape(PhFieldEmitterShape::Box);
    source->setBoxSize({20.0f, 20.0f, 20.0f});
    source->setDensity(20.0f);
    source->setHeat(0.0f);
    add("Source", {0.8f, 0.7f, 0.0f})->addComponent(source);

    // Panes over each other, and one before the smoke.
    if (isMore) {
      auto copies = std::make_shared<PhMeshCopiesComponent3d>();
      copies->setMesh(
          PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
              PhPrimitiveMesh3d::makeBoxGeometry(0.8f, 0.6f, 0.02f))));
      copies->setMaterials({glass(0.4f, true)});
      copies->change(&PhMeshCopySettings::gridCount, PhVector3i(2, 1, 3),
                     "gridCount");
      copies->change(&PhMeshCopySettings::spacing, PhVector3f(0.4f, 1.0f, 0.2f),
                     "spacing");
      add("Glass", {0.8f, -0.7f, 0.0f})->addComponent(copies);
    } else {
      show("Glass", {0.8f, -0.7f, 0.0f}, {0.8f, 0.8f, 0.02f},
           glass(0.4f, true));
      show("Glass", {0.6f, -0.5f, 0.3f}, {0.8f, 0.8f, 0.02f},
           glass(0.3f, false));
    }
    show("Glass", {0.8f, 0.4f, -0.9f}, {0.5f, 0.3f, 0.02f}, glass(0.5f, true));
    show("Wall", {0.0f, 0.7f, -0.05f}, {0.9f, 0.5f, 0.02f}, dark);
    // As large as it is for the light to be read off it.
    auto lamp = std::make_shared<PhUnlitMaterial3dResource>();
    lamp->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
    show("Lamp", {0.0f, 0.0f, 0.0f}, {0.2f, 0.2f, 0.02f}, lamp);

    ASSERT_TRUE(scenes.registerScene(kRoom, room));
    settings.scenes = {kRoom};
    settings.width = settings.height = kSize;
    settings.samples = samples;
    settings.duration = 0.4;
    settings.passes = true;
    codec->isDeep = codec->light = true;
    const PhDiagnostic result = phRenderMovie(settings);
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const Written &written = codec->written;
    auto names = written.names;
    std::ranges::sort(names);
    ASSERT_EQ(names, (std::vector<std::string>{"Dust", "Glass", "Lamp", "Smoke",
                                               "Wall"}));
    const auto *halves =
        reinterpret_cast<const uint16_t *>(written.frames.back().data());
    double whole = 0.0;
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i)
      whole = std::max(whole, double(phHalfToFloat(halves[i * 4 + 2])));
    double sum[3] = {}, squares[3] = {}, covered[3] = {};
    int parts[3] = {}; // points that are seen through in part
    for (size_t i = 0; i < size_t(kSize) * kSize; ++i) {
      double there[3] = {}; // dust, smoke, glass and lamp
      for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
        const auto [thing, count] =
            written.shares[i * PhMoviePasses::MostThings + rank];
        if (thing == 0)
          continue;
        const std::string &name = written.names.at(thing - 1);
        if (name == "Wall")
          continue;
        there[name == "Dust"    ? 0
              : name == "Smoke" ? 1
                                : 2] += double(count) / samples;
      }
      for (int which = 0; which < 3; ++which) {
        const double seen = phHalfToFloat(halves[i * 4 + which]) / whole;
        const double off = there[which] - seen;
        sum[which] += off;
        squares[which] += off * off;
        covered[which] += seen;
        parts[which] += seen > 0.05 && seen < 0.95;
      }
    }
    for (int which = 0; which < 3; ++which) {
      SCOPED_TRACE(which);
      EXPECT_GT(parts[which], 100);
      const double most = samples == 16 ? 0.1 : 0.045;
      EXPECT_LT(std::sqrt(squares[which] / parts[which]), most);
      EXPECT_LT(std::abs(sum[which]), 0.04 * covered[which]);
    }
    scenes.unregisterScene(kRoom);
  }
}

// What light goes through and that draws what is behind it itself has all of
// each point, whatever its opacity says.
TEST_F(PhMovieRenderTest, WhatBendsLightCoversWhatIsBehind) {
  constexpr const char *kRoom = "scenes/room.scene";
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto room = std::make_shared<PhScene3d>();
  auto *eye = room->rootNode()->createChild("Eye");
  eye->transform().setPosition({0.0f, 0.0f, -4.0f});
  eye->addComponent(std::make_shared<PhCameraComponent3d>());
  eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  const auto show = [&](const std::string &name, float across, float depth,
                        std::shared_ptr<PhMesh3d> shown,
                        std::shared_ptr<PhMaterial3dResource> look) {
    auto *node = room->rootNode()->createChild(name);
    node->transform().setPosition({across, 0.0f, depth});
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(
        std::make_shared<PhMesh3dResource>(std::move(shown))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(look));
    node->addComponent(renderer);
  };
  auto lens = std::make_shared<PhPbrMaterial3dResource>();
  lens->setTransmissionWeight(1.0f);
  lens->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.3f));
  const auto box = [](float size) {
    return PhPrimitiveMesh3d::makeBoxGeometry(size, size, 0.1f);
  };
  show("Lens", -0.6f, 0.0f, box(1.0f), lens);
  // One that blends, by a picture that lies by the second coordinates: there it
  // is half of it, and none of it anywhere else.
  auto image = std::make_shared<PhImage>(4, 1, PhImage::Format::RGBA8);
  image->fill(PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  for (const int x : {2, 3})
    image->data()[x * 4 + 3] = 128;
  auto half = std::make_shared<PhImageTextureResource>();
  half->setImage(image);
  auto veil = std::make_shared<PhPbrMaterial3dResource>();
  veil->setBaseColorMap(PhRef<PhTextureResource>(half));
  veil->setTransparent(true);
  veil->setDoubleSided(false);
  PhUvPlacement second;
  second.uvSet = 1;
  veil->setMapPlacements({{PhPbrMap::BaseColor, second}});
  auto cloth = box(1.0f);
  cloth->setSecondTexCoords(
      std::vector<PhVector2f>(cloth->vertexCount(), PhVector2f(0.75f, 0.5f)));
  show("Veil", 0.6f, 0.0f, cloth, veil);
  show("Wall", 0.0f, 0.5f, box(4.0f),
       std::make_shared<PhUnlitMaterial3dResource>());
  ASSERT_TRUE(scenes.registerScene(kRoom, room));
  settings.scenes = {kRoom};
  settings.width = settings.height = kSize;
  settings.samples = 4;
  settings.duration = 0.1;
  settings.passes = true;
  codec->isDeep = codec->light = true;
  const PhDiagnostic result = phRenderMovie(settings);
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const Written &written = codec->written;
  ASSERT_EQ(written.names.size(), 3u);
  // Of what is that far to the side, in the middle.
  const auto countOf = [&](const std::string &name, int across) {
    const size_t at = size_t(kSize) * (kSize / 2) + kSize / 2 + across;
    int all = 0;
    for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
      const auto [thing, count] =
          written.shares[at * PhMoviePasses::MostThings + rank];
      all += thing > 0 && written.names.at(thing - 1) == name ? count : 0;
    }
    return all;
  };
  const int side = countOf("Lens", -kSize / 8) > 0 ? 1 : -1;
  EXPECT_EQ(countOf("Lens", -side * kSize / 8), 4);
  EXPECT_EQ(countOf("Veil", side * kSize / 8), 2);
  EXPECT_EQ(countOf("Wall", side * kSize / 8), 2);
  scenes.unregisterScene(kRoom);
}

// Both eyes' pictures make one frame; the depth of two places does not.
TEST_F(PhMovieRenderTest, APictureOfBothEyesHasNoDepth) {
  constexpr const char *kRoom = "scenes/room.scene";
  bool isFirst = true;
  for (const auto &[layout, passes] :
       {std::pair(PhStereoLayout::SideBySide, false),
        {PhStereoLayout::SideBySide, true},
        {PhStereoLayout::RightEye, true}}) {
    SCOPED_TRACE(std::format("layout {} passes {}", int(layout), passes));
    if (!std::exchange(isFirst, false)) {
      TearDown();
      SetUp();
    }
    auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
    auto room = std::make_shared<PhScene3d>();
    auto *eye = room->rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setStereoLayout(layout);
    eye->addComponent(camera);
    ASSERT_TRUE(scenes.registerScene(kRoom, room));
    settings.scenes = {kRoom};
    settings.duration = 0.1;
    settings.passes = passes;
    codec->isDeep = passes;
    const PhDiagnostic result = phRenderMovie(settings);
    if (passes && layout == PhStereoLayout::SideBySide) {
      EXPECT_EQ(result.severity, PhSeverity::Error);
      EXPECT_NE(result.message.find("both eyes"), std::string::npos)
          << result.message;
    } else {
      EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
      EXPECT_FALSE(codec->written.frames.empty());
      EXPECT_EQ(codec->written.distances.empty(), !passes);
    }
    scenes.unregisterScene(kRoom);
  }
}

TEST_F(PhMovieRenderTest, OnlyADeepPictureHasPasses) {
  settings.passes = true;
  PhDiagnostic result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Error);
  EXPECT_NE(result.message.find(".exr"), std::string::npos) << result.message;
  TearDown();
  SetUp();
  settings.passes = true;
  codec->isDeep = true;
  settings.duration = 0.1;
  addBox(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
  result = phRenderMovie(settings);
  EXPECT_EQ(result.severity, PhSeverity::Ok) << result.message;
  EXPECT_TRUE(codec->written.distances.empty()) << "a canvas has no depth";
  EXPECT_TRUE(codec->written.normals.empty());
  EXPECT_EQ(codec->written.names, std::vector<std::string>{"Half"});
}

// How much of a point is of the thing of a name.
static double shareAt(const Written &written, size_t point,
                      std::string_view name) {
  double sum = 0.0;
  for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
    const auto [thing, samples] =
        written.shares.at(point * PhMoviePasses::MostThings + rank);
    if (thing != 0 && written.names.at(thing - 1) == name)
      sum += double(samples) / written.samples;
  }
  return sum;
}

// Things in one colour each, named after it, so that the picture says itself
// how much of each is where. "Dark" is what is there and has no light. Returns
// how many points were as they should.
static size_t pointsAlike(const Written &written, double tolerance) {
  static constexpr const char *kLights[] = {"Red", "Green", "Blue"};
  const auto &frame = written.frames.back();
  size_t alike = 0;
  for (size_t i = 0; i < frame.size() / 4; ++i) {
    double worst = 0.0, dark = frame[i * 4 + 3] / 255.0;
    for (int channel = 0; channel < 3; ++channel) {
      const double light = frame[i * 4 + channel] / 255.0;
      dark -= light;
      worst = std::max(worst,
                       std::abs(light - shareAt(written, i, kLights[channel])));
    }
    worst = std::max(worst, std::abs(dark - shareAt(written, i, "Dark")) / 2.0);
    alike += worst <= tolerance;
  }
  return alike;
}

// Faded, see-through, blurred, cut out, drawn out along their way and in one
// another: the masks are what the picture is made of.
TEST_F(PhMovieRenderTest, AMaskTellsHowMuchOfALayerIsSeen) {
  for (const bool isScaled : {false, true}) {
    SCOPED_TRACE(isScaled);
    if (isScaled) {
      TearDown();
      SetUp();
    }
    canvasLayer->getComponent<PhCanvasLayerComponent>()->setBackgroundColor(
        PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    const auto box = [&](PhLayer &in, const char *name, const PhVector2f &at,
                         const PhVector2f &size, float turn, float opacity) {
      const std::string_view is(name);
      auto *made = in.addChild(std::make_unique<PhLayer>(name));
      made->setPosition(at);
      made->setSize(size);
      made->setRotation(turn);
      made->setOpacity(opacity);
      auto fill = std::make_shared<PhSolidColorLayerComponent>();
      fill->setColor(PhColor(is == "Red", is == "Green", is == "Blue", 1.0f));
      made->addComponent(fill);
      made->addComponent(std::make_shared<PhRendererLayerComponent>());
      return made;
    };
    const auto group = [&](PhLayer &in, float opacity) {
      auto *made = in.addChild(std::make_unique<PhLayer>("Together"));
      made->setSize({float(kSize), float(kSize)});
      made->setOpacity(opacity);
      made->addComponent(std::make_shared<PhGroupLayerComponent>());
      return made;
    };
    box(*canvasLayer, "Red", {-12.0f, 8.0f}, {30.0f, 26.0f}, 20.0f, 1.0f);
    box(*canvasLayer, "Green", {2.0f, 4.0f}, {24.0f, 24.0f}, 0.0f, 0.5f);

    auto *soft = group(*canvasLayer, 0.6f);
    auto blur = std::make_shared<PhBlurLayerComponent>();
    blur->setRadius(4.0f);
    soft->addComponent(blur);
    box(*soft, "Blue", {-6.0f, -10.0f}, {28.0f, 18.0f}, -12.0f, 1.0f);
    auto *within = group(*soft, 0.7f);
    box(*within, "Red", {4.0f, -14.0f}, {10.0f, 26.0f}, 0.0f, 1.0f);

    auto *cut = group(*canvasLayer, 1.0f);
    auto *matte =
        box(*cut, "Matte", {16.0f, 14.0f}, {20.0f, 20.0f}, 30.0f, 0.8f);
    cut->getComponent<PhGroupLayerComponent>()->setMatte(PhRef<PhLayer>(matte));
    box(*cut, "Green", {16.0f, 14.0f}, {30.0f, 30.0f}, 0.0f, 1.0f);

    auto *moves = box(*canvasLayer, "Blue", {}, {8.0f, 8.0f}, 0.0f, 1.0f);
    auto smear = std::make_shared<PhMotionBlurLayerComponent>();
    smear->setShutterAngle(360.0f);
    moves->addComponent(smear);
    watcher->also = [moves, x = -20.0f]() mutable {
      moves->setPosition({x += 8.0f, -20.0f});
    };
    box(*canvasLayer, "Dark", {20.0f, -4.0f}, {14.0f, 40.0f}, 8.0f, 0.7f);
    box(*canvasLayer, "Unseen", {200.0f, 0.0f}, {14.0f, 40.0f}, 0.0f, 1.0f);

    settings.duration = 0.1;
    settings.alpha = settings.passes = true;
    codec->isDeep = true;
    if (isScaled) {
      settings.width = 3 * kSize;
      settings.height = 2 * kSize;
    }
    const PhDiagnostic result = phRenderMovie(settings);
    watcher->also = {};
    ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
    const Written &written = codec->written;
    auto names = written.names;
    std::ranges::sort(names);
    EXPECT_EQ(names,
              (std::vector<std::string>{"Blue", "Dark", "Green", "Red"}));
    const size_t points =
        size_t(written.format.width) * size_t(written.format.height);
    ASSERT_EQ(written.shares.size(), points * PhMoviePasses::MostThings);
    EXPECT_EQ(pointsAlike(written, 0.02), points);
    if (isScaled)
      for (size_t y = 0; y < size_t(written.format.height); ++y)
        ASSERT_EQ(written.shares
                      .at(y * written.format.width * PhMoviePasses::MostThings)
                      .thing,
                  0)
            << "beside the canvas";
    size_t whole = 0, partly = 0;
    for (size_t i = 0; i < points; ++i)
      for (const auto &name : names) {
        const double share = shareAt(written, i, name);
        whole += share > 0.99;
        partly += share > 0.1 && share < 0.9;
      }
    EXPECT_GT(whole, 200u);
    EXPECT_GT(partly, 800u);
  }
}

// What an edge has not brought in yet is not there. A light that goes over a
// layer changes its colour, and not how much of it there is.
TEST_F(PhMovieRenderTest, AMaskIsOfWhatAnEdgeHasPassed) {
  canvasLayer->getComponent<PhCanvasLayerComponent>()->setBackgroundColor(
      PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  auto *wiped = addBox(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
  wiped->setName("Red");
  auto wipe = std::make_shared<PhWipeLayerComponent>();
  wipe->setProgress(0.5f);
  wipe->setSoftness(0.5f);
  wiped->addComponent(wipe);
  auto *gone = addBox(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 1.0f);
  gone->setName("Green");
  auto before = std::make_shared<PhWipeLayerComponent>();
  before->setProgress(0.0f);
  gone->addComponent(before);
  settings.duration = 0.1;
  settings.alpha = settings.passes = codec->isDeep = true;
  PhDiagnostic result = phRenderMovie(settings);
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
  EXPECT_EQ(codec->written.names, std::vector<std::string>{"Red"});
  const size_t points = codec->written.frames.back().size() / 4;
  EXPECT_EQ(pointsAlike(codec->written, 0.02), points);
  size_t partly = 0;
  for (size_t i = 0; i < points; ++i) {
    const double share = shareAt(codec->written, i, "Red");
    partly += share > 0.1 && share < 0.9;
  }
  EXPECT_GT(partly, 100u);

  const std::vector<uint8_t> plain = codec->written.frames.back();
  const auto shares = codec->written.shares;
  auto shine = std::make_shared<PhShineLayerComponent>();
  shine->setProgress(0.5f);
  wiped->addComponent(shine);
  result = phRenderMovie(settings);
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
  EXPECT_NE(codec->written.frames.back(), plain) << "nothing shone";
  ASSERT_EQ(codec->written.shares.size(), shares.size());
  for (size_t i = 0; i < points; ++i)
    ASSERT_NEAR(shareAt(codec->written, i, "Red"),
                shares[i * PhMoviePasses::MostThings].thing == 0
                    ? 0.0
                    : double(shares[i * PhMoviePasses::MostThings].samples) /
                          codec->written.samples,
                0.01)
        << i;
}

// However it is blended, what is in front of another covers it.
TEST_F(PhMovieRenderTest, ABlendedLayerCoversWhatIsUnderIt) {
  addBox(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f)->setName("Under");
  auto *over = addBox(PhColor(0.5f, 0.5f, 0.5f, 1.0f), 0.25f);
  over->setName("Over");
  auto group = std::make_shared<PhGroupLayerComponent>();
  group->setBlendMode(PhGroupLayerComponent::BlendMode::Multiply);
  over->addComponent(group);
  settings.duration = 0.1;
  settings.passes = codec->isDeep = true;
  const PhDiagnostic result = phRenderMovie(settings);
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const size_t point = size_t(kSize) * kSize / 2 + 8;
  EXPECT_NEAR(shareAt(codec->written, point, "Under"), 0.75, 0.01);
  EXPECT_NEAR(shareAt(codec->written, point, "Over"), 0.25, 0.01);
}

// Of a frame that is the mean of several pictures they are too.
TEST_F(PhMovieRenderTest, AMaskOfALayerThatMovesIsOfAllItsPictures) {
  auto *box = addBox(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
  box->setSize({16.0f, float(kSize)});
  watcher->also = [box, x = -24.0f]() mutable {
    box->setPosition({x += 2.0f, 0.0f});
  };
  settings.duration = 0.1;
  settings.samples = 4;
  settings.shutterAngle = 360.0;
  settings.passes = codec->isDeep = true;
  const PhDiagnostic result = phRenderMovie(settings);
  watcher->also = {};
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const Written &written = codec->written;
  double sum = 0.0;
  std::set<int> quarters;
  for (int x = 0; x < kSize; ++x) {
    const double share =
        shareAt(written, size_t(kSize) * kSize / 2 + x, "Half");
    EXPECT_NEAR(share * 4.0, std::round(share * 4.0), 0.01) << x;
    quarters.insert(int(std::lround(share * 4.0)));
    sum += share;
  }
  EXPECT_NEAR(sum, 16.0, 0.1);
  EXPECT_EQ(quarters, (std::set<int>{0, 1, 2, 3, 4}));
}

TEST_F(PhMovieRenderTest, AMaskTellsHowMuchOfASpriteIsSeen) {
  constexpr const char *kFlat = "scenes/flat.scene";
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto flat = std::make_shared<PhScene2d>();
  auto *eye = flat->createNode("Eye");
  auto camera = std::make_shared<PhCameraComponent2d>();
  camera->setSize(1.0f);
  camera->setResolution({kSize, kSize});
  camera->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  eye->addComponent(camera);
  auto image = std::make_shared<PhImage>(8, 8, PhImage::Format::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      image->setPixel(x, y, PhColor(1.0f, 1.0f, 1.0f, (x + y) % 3 / 2.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  const auto add = [&](const char *name, const PhVector2f &at, float turn,
                       int order, float opacity) {
    const std::string_view is(name);
    auto *node = flat->createNode(name);
    node->setPosition(at);
    node->setRotation(turn);
    auto sprite = std::make_shared<PhSpriteComponent2d>();
    sprite->setPixelsPerUnit(8.0f);
    sprite->setTexture(PhRef<PhTextureResource>(texture));
    sprite->setColor(
        PhColor(is == "Red", is == "Green", is == "Blue", opacity));
    sprite->setSortingOrder(order);
    node->addComponent(sprite);
  };
  add("Red", {-0.3f, 0.2f}, 20.0f, 2, 1.0f);
  add("Green", {0.1f, 0.0f}, 0.0f, 1, 1.0f);
  add("Blue", {0.3f, -0.3f}, -30.0f, 3, 0.6f);
  add("Dark", {0.0f, -0.4f}, 45.0f, 2, 1.0f);
  add("Red", {0.4f, 0.4f}, 0.0f, 0, 1.0f);
  add("Unseen", {5.0f, 0.0f}, 0.0f, 9, 1.0f);
  ASSERT_TRUE(scenes.registerScene(kFlat, flat));
  settings.scenes = {kFlat};
  settings.duration = 0.1;
  settings.alpha = settings.passes = codec->isDeep = true;
  const PhDiagnostic result = phRenderMovie(settings);
  ASSERT_EQ(result.severity, PhSeverity::Ok) << result.message;
  const Written &written = codec->written;
  auto names = written.names;
  std::ranges::sort(names);
  EXPECT_EQ(names, (std::vector<std::string>{"Blue", "Dark", "Green", "Red"}));
  const size_t points = size_t(kSize) * kSize;
  ASSERT_EQ(written.shares.size(), points * PhMoviePasses::MostThings);
  // Where the edges of two cross within a pixel, each is there by how much of
  // it that covers, whichever part: a little off from what the samples show.
  EXPECT_GE(pointsAlike(written, 0.02), points - 8);
  EXPECT_EQ(pointsAlike(written, 0.05), points);
  size_t partly = 0;
  for (size_t i = 0; i < points; ++i)
    for (const auto &name : names)
      partly += shareAt(written, i, name) > 0.1;
  EXPECT_GT(partly, 1500u);
  scenes.unregisterScene(kFlat);
}

TEST(PhThingSharesTest, TheLeastOfTooManyIsLeftOut) {
  PhThingShares shares;
  shares.begin(1);
  std::vector<std::string> names;
  for (int i = 0; i < 12; ++i)
    names.push_back(std::format("Layer {}", i));
  for (size_t first = 0; first < names.size(); first += 3) {
    const uint8_t covers[4] = {uint8_t(first + 1), uint8_t(first + 2),
                               uint8_t(first + 3), 255};
    shares.addCovers(covers, std::span(names).subspan(first, 3));
  }
  shares.end();
  for (int rank = 0; rank < PhMoviePasses::MostThings; ++rank) {
    const auto [thing, samples] = shares.shares().at(rank);
    EXPECT_EQ(samples, 12 - rank);
    EXPECT_EQ(shares.names().at(thing - 1), std::format("Layer {}", 11 - rank));
  }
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
  EXPECT_NE(why([](auto &s) {
              s.file = "show.png";
              s.color = PhOutputColor::Pq;
            }).find(".png is SDR"),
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

// Read back as a reader of the format does: every half where it was.
TEST(PhExrWriterTest, HoldsEveryHalf) {
  constexpr int kWidth = 37;
  constexpr int kHeight = 35; // two whole blocks and a part of one
  std::vector<uint16_t> pixels(size_t(kWidth) * kHeight * 4);
  uint32_t noise = 1;
  for (size_t i = 0; i < pixels.size(); ++i) {
    noise = noise * 1664525u + 1013904223u;
    // Noise, which does not get smaller, below lines that do.
    pixels[i] = i < pixels.size() / 2 ? uint16_t(0x3c00 + i % 4)
                                      : uint16_t(noise >> 18);
  }
  const PhByteArray file =
      phEncodeExr({reinterpret_cast<const uint8_t *>(pixels.data()),
                   kWidth,
                   kHeight,
                   true,
                   {24, 1}});
  const uint8_t *data = file.data();
  const auto number = [&](size_t at) {
    int32_t value = 0;
    std::memcpy(&value, data + at, 4);
    return value;
  };
  ASSERT_GT(file.size(), 8u);
  EXPECT_EQ(number(0), 20000630);
  // Over the attributes: a name, a type, a size and that much.
  size_t at = 8;
  while (data[at] != 0) {
    at += std::strlen(reinterpret_cast<const char *>(data + at)) + 1;
    at += std::strlen(reinterpret_cast<const char *>(data + at)) + 1;
    at += 4 + size_t(number(at));
    ASSERT_LT(at, file.size());
  }
  ++at;
  constexpr int kLine = kWidth * 4 * 2;
  for (int block = 0; block < 3; ++block) {
    const size_t chunk = size_t(number(at + size_t(block) * 8));
    const int first = number(chunk);
    const int size = number(chunk + 4);
    EXPECT_EQ(first, block * 16);
    const int lines = std::min(16, kHeight - first);
    std::vector<uint8_t> raw(size_t(lines) * kLine);
    if (size_t(size) == raw.size()) {
      std::memcpy(raw.data(), data + chunk + 8, raw.size());
    } else {
      std::vector<uint8_t> prepared(raw.size());
      mz_ulong length = mz_ulong(prepared.size());
      ASSERT_EQ(mz_uncompress(prepared.data(), &length, data + chunk + 8,
                              mz_ulong(size)),
                MZ_OK);
      ASSERT_EQ(length, prepared.size());
      for (size_t i = 1; i < prepared.size(); ++i)
        prepared[i] = uint8_t(prepared[i - 1] + prepared[i] - 128);
      const size_t half = (raw.size() + 1) / 2;
      for (size_t i = 0; i < raw.size(); ++i)
        raw[i] = prepared[(i & 1 ? half : 0) + i / 2];
    }
    for (int y = 0; y < lines; ++y)
      for (int c = 0; c < 4; ++c)
        for (int x = 0; x < kWidth; ++x) {
          uint16_t value = 0;
          std::memcpy(&value, &raw[size_t(y) * kLine + (c * kWidth + x) * 2],
                      2);
          // A, B, G, R.
          ASSERT_EQ(value,
                    pixels[(size_t(first + y) * kWidth + x) * 4 + (3 - c)]);
        }
  }
}

// The most first, one name one thing, whatever number it has in a picture.
TEST(PhThingSharesTest, CountsByName) {
  PhThingShares things;
  things.begin(3);
  // Point by point: always A; A, B, B; nothing, B, C.
  const uint8_t first[] = {1, 0, 0, 255, 1, 0, 0, 255, 0, 0, 0, 0};
  const uint8_t second[] = {2, 0, 0, 255, 1, 0, 0, 255, 1, 0, 0, 255};
  things.add(first, {"A", "Unseen"});
  things.add(second, {"B", "A"});
  std::vector<std::string> many(300, "Unseen");
  many[0] = "A";
  many[298] = "B";
  many[299] = "C";
  const uint8_t third[] = {1, 0, 0, 255, 43, 1, 0, 255, 44, 1, 0, 255};
  things.add(third, many);
  things.end();
  EXPECT_EQ(things.names(), (std::vector<std::string>{"A", "B", "C"}));
  const auto at = [&](size_t point, size_t rank) {
    const auto share =
        things.shares()[point * PhMoviePasses::MostThings + rank];
    return std::pair<int, int>(share.thing, share.samples);
  };
  EXPECT_EQ(at(0, 0), std::pair(1, 3));
  EXPECT_EQ(at(0, 1), std::pair(0, 0));
  EXPECT_EQ(at(1, 0), std::pair(2, 2));
  EXPECT_EQ(at(1, 1), std::pair(1, 1));
  EXPECT_EQ(at(2, 0), std::pair(2, 1));
  EXPECT_EQ(at(2, 1), std::pair(3, 1));
}

// By the examples of its specification.
TEST(PhCryptomatteTest, NamesThingsAsTheSpecificationDoes) {
  EXPECT_EQ(phMurmurHash("torus"), 4053562365u);
  EXPECT_FLOAT_EQ(phCryptomatteId("torus"), -1.54943624832e+30f);
  constexpr const char *kPlain =
      "\xd1\x80\xd0\xb0\xd0\xb2\xd0\xbd\xd0\xb8\xd0\xbd\xd0\xb0";
  EXPECT_EQ(phMurmurHash(kPlain), 2518896926u);
  EXPECT_FLOAT_EQ(phCryptomatteId(kPlain), -1.31926312124e-25f);
  // An id is a number whatever the name.
  for (int i = 0; i < 5000; ++i)
    EXPECT_TRUE(std::isnormal(phCryptomatteId(std::to_string(i)))) << i;

  EXPECT_EQ(phCryptomatteChannel(0, false), "CryptoObject00.r");
  EXPECT_EQ(phCryptomatteChannel(0, true), "CryptoObject00.g");
  EXPECT_EQ(phCryptomatteChannel(5, false), "CryptoObject02.b");
  EXPECT_EQ(phCryptomatteChannel(5, true), "CryptoObject02.a");
  const auto texts = phCryptomatteTexts({"bunny", "default", "a \"b\""});
  ASSERT_EQ(texts.size(), 4u);
  for (const auto &[name, value] : texts)
    EXPECT_LE(name.size(), 31u) << name;
  EXPECT_TRUE(texts[0].first.ends_with("/name"));
  EXPECT_EQ(texts[0].second, "CryptoObject");
  EXPECT_NE(texts[3].second.find(R"("bunny":"13851a76","default":"42c9679f")"),
            std::string::npos)
      << texts[3].second;
  EXPECT_NE(texts[3].second.find(R"("a \"b\"":)"), std::string::npos)
      << texts[3].second;
}

// More than the colours, in the order of the names, floats among halves.
TEST(PhExrWriterTest, HoldsOtherChannelsByName) {
  constexpr int kWidth = 5;
  constexpr int kHeight = 3;
  std::vector<uint16_t> pixels(size_t(kWidth) * kHeight * 4, 0x3c00);
  std::vector<float> metres(size_t(kWidth) * kHeight * 2);
  for (size_t i = 0; i < metres.size(); ++i)
    metres[i] = float(i) * 1.25f;
  PhExrPicture picture{reinterpret_cast<const uint8_t *>(pixels.data()), kWidth,
                       kHeight};
  picture.others = {
      {"backward.u", true, reinterpret_cast<const uint8_t *>(&metres[1]), 8},
      {"Z", true, reinterpret_cast<const uint8_t *>(&metres[0]), 8},
      {"N.X", false, reinterpret_cast<const uint8_t *>(&pixels[0]), 8}};
  picture.texts = {{"what/it/is", "a test"}};
  const PhByteArray file = phEncodeExr(picture);
  const uint8_t *data = file.data();
  const std::string all(reinterpret_cast<const char *>(data), file.size());
  EXPECT_NE(all.find(std::string("what/it/is\0string\0\6\0\0\0a test", 28)),
            std::string::npos);
  size_t at = 8 + sizeof("channels") + sizeof("chlist") + 4;
  std::vector<std::string> names;
  std::vector<int> kinds;
  while (data[at] != 0) {
    names.emplace_back(reinterpret_cast<const char *>(data + at));
    at += names.back().size() + 1;
    kinds.push_back(data[at]);
    at += 16;
  }
  EXPECT_EQ(names, (std::vector<std::string>{"B", "G", "N.X", "R", "Z",
                                             "backward.u"}));
  EXPECT_EQ(kinds, (std::vector<int>{1, 1, 1, 1, 2, 2}));

  // The one block is the last thing there is.
  constexpr size_t kLine = kWidth * (4 * 2 + 2 * 4);
  std::vector<uint8_t> raw(kLine * kHeight);
  size_t block = 0;
  for (size_t i = at; i + 8 < file.size() && block == 0; ++i) {
    int32_t first = 0, size = 0;
    std::memcpy(&first, data + i, 4);
    std::memcpy(&size, data + i + 4, 4);
    if (first == 0 && size > 0 && i + 8 + size_t(size) == file.size())
      block = i;
  }
  ASSERT_GT(block, 0u);
  const size_t size = file.size() - block - 8;
  if (size < raw.size()) {
    mz_ulong length = mz_ulong(raw.size());
    ASSERT_EQ(
        mz_uncompress(raw.data(), &length, data + block + 8, mz_ulong(size)),
        MZ_OK);
    for (size_t i = 1; i < raw.size(); ++i)
      raw[i] = uint8_t(raw[i - 1] + raw[i] - 128);
    std::vector<uint8_t> mixed(raw.size());
    for (size_t i = 0; i < raw.size(); ++i)
      mixed[i] = raw[(i & 1 ? (raw.size() + 1) / 2 : 0) + i / 2];
    raw = std::move(mixed);
  } else {
    std::memcpy(raw.data(), data + block + 8, raw.size());
  }
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x)
      for (int c = 0; c < 2; ++c) {
        float value = 0.0f;
        std::memcpy(&value,
                    raw.data() + size_t(y) * kLine +
                        size_t(kWidth) * (8 + size_t(c) * 4) + size_t(x) * 4,
                    4);
        EXPECT_EQ(value, metres[(size_t(y) * kWidth + x) * 2 + c])
            << x << ", " << y << ", " << c;
      }
}
