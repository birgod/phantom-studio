#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/PhAssetTypeDesc.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhShowClock.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhVolumeReel.hpp>
#include <resource/3d/PhVolumeMaterialResource.hpp>
#include <resource/3d/PhVolumeResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhVolumeRendererComponent3d.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Volumes from files, by the picture they make. The files are of a kind of this
// test's own: a word for each channel, and how much of it there is all over a
// box of 2 m.
namespace {

namespace fs = std::filesystem;
constexpr int kSize = 64;

class BoxCodec : public PhVolumeCodecInterface {
public:
  using Kind = PhVolumeContents::Channel::Kind;
  std::atomic<int> reads{0};
  std::atomic<int> milliseconds{0}; // that each takes
  std::atomic<bool> isHeld{false};

  const char *name() const override { return "box"; }
  const std::vector<std::string> &extensions() const override {
    static const std::vector<std::string> kExtensions = {"boxvol"};
    return kExtensions;
  }
  struct File {
    float density = 0.0f, heat = 0.0f, cell = 0.125f;
    bool isColored = false;
  };
  static bool open(const std::string &path, File &file, std::string &error) {
    std::ifstream in(path);
    std::string word;
    while (in >> word) {
      if (word == "density")
        in >> file.density;
      else if (word == "heat")
        in >> file.heat;
      else if (word == "cell")
        in >> file.cell;
      else if (word == "red")
        file.isColored = true;
      else {
        error = "what is " + word + "?";
        return false;
      }
    }
    return true;
  }
  bool describe(const std::string &path, PhVolumeContents &out,
                std::string &error) const override {
    File file;
    if (!open(path, file, error))
      return false;
    const auto add = [&](const char *called, Kind kind) {
      PhVolumeContents::Channel channel;
      channel.name = called;
      channel.kind = kind;
      channel.cellSize = file.cell;
      // All of it above the ground, and to one side.
      channel.box.expand(PhVector3f(0.0f, 0.0f, -1.0f));
      channel.box.expand(PhVector3f(2.0f, 2.0f, 1.0f));
      out.channels.push_back(std::move(channel));
    };
    if (file.heat > 0.0f)
      add("temperature", Kind::Number);
    add("density", Kind::Number);
    if (file.isColored)
      add("Cd", Kind::Color);
    return true;
  }
  bool read(const std::string &path, const PhVolumeRequest &request,
            PhVolumeCells &out, std::string &error) const override {
    auto &self = const_cast<BoxCodec &>(*this);
    while (self.isHeld)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(self.milliseconds));
    ++self.reads;
    File file;
    if (!open(path, file, error))
      return false;
    const auto fill = [&](auto &channel, const auto &value) {
      const size_t count =
          size_t(request.blocks[0]) * request.blocks[1] * request.blocks[2];
      channel.at.resize(count);
      for (size_t i = 0; i < count; ++i)
        channel.at[i] = uint32_t(i) + 1;
      channel.blocks.resize(count);
      for (auto &block : channel.blocks)
        block.fill(value);
    };
    if (!request.density.empty())
      fill(out.density, file.density);
    if (!request.heat.empty())
      fill(out.heat, file.heat);
    if (!request.color.empty())
      fill(out.color, PhVector3f(1.0f, 0.0f, 0.0f));
    return true;
  }
};

class PhVolumeRenderer : public ::testing::Test {
protected:
  static bool _engineReady;
  static std::shared_ptr<BoxCodec> _codec;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
    _codec = std::make_shared<BoxCodec>();
    PhVolumeCodecs().add(_codec);
    PhAssetTypes::invalidate();
  }
  static void TearDownTestSuite() {
    PhVolumeCodecs().remove("box");
    PhAssetTypes::invalidate();
    _codec.reset();
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhVolumeRendererComponent3d> shown;
  PhColor background{1.0f, 1.0f, 1.0f, 1.0f};
  double now = 0.0;
  fs::path folder;

  // Looks at the middle of the box from the front, without perspective.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    const auto *test = ::testing::UnitTest::GetInstance()->current_test_info();
    folder = fs::temp_directory_path() /
             (std::string("PhVolumeRendererTest_") + test->name());
    fs::remove_all(folder);
    fs::create_directories(folder);
    _codec->milliseconds = 0;
    _codec->isHeld = false;
    _codec->reads = 0;
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto *eye = add("Camera");
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    eye->transform().setPosition({1.0f, 1.0f, 5.0f});
    eye->transform().lookAt(PhVector3f(1.0f, 1.0f, 0.0f));
    camera->setOrthographic(-1.5f, 1.5f, -1.5f, 1.5f, 0.1f, 100.0f);
    camera->setResolution({kSize, kSize});
    scene.setRuntimeCamera(camera.get());
    // Dark: a scene with none is given one.
    auto light = std::make_shared<PhLightComponent3d>();
    light->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    add("Sun")->addComponent(light);
    shown = std::make_shared<PhVolumeRendererComponent3d>();
    add("Volume")->addComponent(shown);
    scene.load();
    scene.advanceContent(now);
  }
  void TearDown() override {
    _codec->isHeld = false;
    std::error_code ignored;
    fs::remove_all(folder, ignored);
  }

  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  std::string write(const std::string &name, const std::string &text) const {
    const fs::path path = folder / name;
    std::ofstream(path) << text;
    return path.string();
  }
  std::shared_ptr<PhVolumeResource> show(const std::string &path) {
    auto volume = std::make_shared<PhVolumeResource>();
    volume->loadSource(path);
    shown->setVolume(PhRef<PhVolumeResource>(volume));
    return volume;
  }
  void step(double seconds = 0.0) {
    now += seconds;
    scene.advanceContent(now);
  }
  // Until what is asked for has been read.
  bool settle(const std::function<bool()> &isDone) {
    const auto end =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < end) {
      step();
      if (isDone())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
  }
  bool settle() {
    return settle([&] { return shown->shownSmoke() != nullptr; });
  }

  // A pixel, as parts of the picture's sides from the top left.
  PhColor pixel(float x = 0.5f, float y = 0.5f) {
    PhScene3dRenderer view;
    view.setSize(kSize, kSize);
    view.setClearColor(background);
    view.postProcess().setToneMapping(PhToneMapping::None);
    if (!view.render(scene) || !view.image())
      return {};
    const PhImage &image = *view.image();
    const uint8_t *at =
        image.data() + (size_t(y * kSize) * kSize + size_t(x * kSize)) * 4;
    const auto light = [](int level) {
      return float(std::pow(level / 255.0, 2.2));
    };
    return PhColor(light(at[0]), light(at[1]), light(at[2]), 1.0f);
  }
};

bool PhVolumeRenderer::_engineReady = false;
std::shared_ptr<BoxCodec> PhVolumeRenderer::_codec;

} // namespace

TEST_F(PhVolumeRenderer, IsWhereTheFileSaysAndAsThick) {
  show(write("one.boxvol", "density 0.5"));
  ASSERT_TRUE(settle()) << shown->status().message;
  // Two metres of it.
  EXPECT_NEAR(pixel().g, std::exp(-1.0f), 0.01f);
  // From the node on, to +x and up.
  EXPECT_LT(pixel(0.2f, 0.8f).g, 0.5f);
  EXPECT_NEAR(pixel(0.1f, 0.5f).g, 1.0f, 0.01f);
  EXPECT_NEAR(pixel(0.5f, 0.9f).g, 1.0f, 0.01f);
  // Thicker by what is set, and where the node is.
  shown->setOpacity(2.0f);
  EXPECT_NEAR(pixel().g, std::exp(-2.0f), 0.01f);
  shown->node()->transform().setPosition({2.0f, 0.0f, 0.0f});
  EXPECT_NEAR(pixel(0.5f - 0.1f).g, 1.0f, 0.01f);
  EXPECT_EQ(shown->status().severity, PhSeverity::Ok);
}

TEST_F(PhVolumeRenderer, HasItsOwnColourAndGlows) {
  scene.setAmbientLight(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  show(write("red.boxvol", "density 20 red"));
  ASSERT_TRUE(settle());
  PhColor seen = pixel();
  EXPECT_NEAR(seen.r, 0.5f, 0.03f);
  EXPECT_LT(seen.g, 0.01f);

  // All that is seen of this one is its flame.
  scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  background = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
  show(write("fire.boxvol", "density 0.0 heat 0.2"));
  PhVolumeLook look;
  look.flame = 1.0f;
  auto material = std::make_shared<PhVolumeMaterialResource>();
  material->setLook(look);
  shown->setMaterial(PhRef<PhVolumeMaterialResource>(material));
  ASSERT_TRUE(settle());
  const float cool = pixel().r;
  shown->setHeatScale(4.0f);
  const float warm = pixel().r;
  EXPECT_GT(warm, cool + 0.05f);
  shown->setHeatScale(0.0f);
  EXPECT_NEAR(pixel().r, 0.0f, 0.01f);
}

TEST_F(PhVolumeRenderer, StandsUpWhicheverAxisIsUp) {
  const auto volume = show(write("up.boxvol", "density 2"));
  ASSERT_TRUE(settle());
  EXPECT_LT(pixel(0.5f, 0.5f).g, 0.1f);
  // Its z becomes up, from -1 to 1 m, and its y goes away from the camera.
  volume->setUpAxis(PhVolumeUpAxis::Z);
  shown->node()->transform().setPosition({0.0f, 0.0f, 0.0f});
  ASSERT_TRUE(settle());
  EXPECT_NEAR(pixel(0.5f, 0.3f).g, 1.0f, 0.01f) << "nothing above 1 m";
  EXPECT_LT(pixel(0.5f, 0.7f).g, 0.1f);
  EXPECT_NEAR(shown->boxMatrix()(2, 3), -1.0f, 1e-4f);
}

TEST_F(PhVolumeRenderer, PlaysItsFrames) {
  // Each hides more than the last.
  for (int i = 0; i < 5; ++i)
    write(std::format("s.{:03}.boxvol", i),
          std::format("density {}", i * 0.25));
  const auto volume = show((folder / "s.000.boxvol").string());
  volume->setFrameRate(10.0);
  const auto frameSeen = [&] {
    return int(std::lround(-std::log(std::max(pixel().g, 1e-4f)) / 0.5f));
  };
  const auto isThere = [&](int frame) {
    return settle([&] { return frameSeen() == frame; });
  };
  ASSERT_TRUE(settle());
  EXPECT_EQ(frameSeen(), 0) << "stopped, the first";
  EXPECT_DOUBLE_EQ(shown->duration(), 0.5);

  shown->seek(0.3);
  ASSERT_TRUE(settle([&] {
    return shown->status().message.find("Frame 4 of 5") != std::string::npos;
  }));
  EXPECT_EQ(frameSeen(), 3) << "told of once it is what is seen";
  shown->play();
  step(0.1);
  EXPECT_TRUE(isThere(4));
  step(0.1);
  EXPECT_TRUE(isThere(0)) << "again from the beginning";
  shown->setPlaybackRate(-1.0);
  step(0.1);
  EXPECT_TRUE(isThere(4)) << "and back over it";
  shown->setPlaybackRate(1.0);
  shown->setLoop(false);
  step(3.0);
  EXPECT_TRUE(isThere(4));
  EXPECT_FALSE(shown->isPlaying());
  shown->stop();
  EXPECT_TRUE(isThere(0));
  EXPECT_LE(_codec->reads, 5) << "each is read once";
}

TEST_F(PhVolumeRenderer, TellsOfAFrameThatCannotBeRead) {
  write("s.000.boxvol", "density 0.5");
  write("s.001.boxvol", "nonsense");
  write("s.002.boxvol", "density 1");
  const auto volume = show((folder / "s.000.boxvol").string());
  volume->setFrameRate(10.0);
  EXPECT_NE(volume->problem().find("s.001.boxvol"), std::string::npos);
  EXPECT_EQ(volume->frameCount(), 3) << "its time still passes";
  ASSERT_TRUE(settle());
  shown->seek(0.1);
  EXPECT_TRUE(
      settle([&] { return shown->status().severity == PhSeverity::Error; }));
  EXPECT_NEAR(pixel().g, std::exp(-1.0f), 0.01f) << "the one before stays";
  shown->seek(0.2);
  EXPECT_TRUE(
      settle([&] { return std::abs(pixel().g - std::exp(-2.0f)) < 0.01f; }));
}

TEST_F(PhVolumeRenderer, MakesAFinerFileCoarser) {
  // Forty cells along each side.
  show(write("fine.boxvol", "density 0.5 cell 0.05"));
  ASSERT_TRUE(settle());
  const auto cell = [&] { return shown->drawnBox().cellSize; };
  EXPECT_FLOAT_EQ(cell(), 0.05f);
  EXPECT_EQ(shown->status().message.find("in the file"), std::string::npos);
  // A little too fine: as fine as it may be.
  shown->setMaxCells(32);
  step();
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(cell(), 0.0625f);
  EXPECT_NEAR(shown->boxSize().x(), 2.0f, 1e-4f);
  EXPECT_NE(shown->status().message.find("in the file"), std::string::npos);
  // Much: three to one.
  shown->setMaxCells(4);
  EXPECT_EQ(shown->maxCells(), 16) << "no fewer than that";
  step();
  ASSERT_TRUE(settle());
  EXPECT_FLOAT_EQ(cell(), 0.15f);
}

TEST_F(PhVolumeRenderer, SaysWhyThereIsNothing) {
  step();
  EXPECT_EQ(shown->status().severity, PhSeverity::Info);
  show((folder / "none.boxvol").string());
  step();
  EXPECT_EQ(shown->status().severity, PhSeverity::Error);
  show(write("plain.vdbx", "density 1"));
  step();
  EXPECT_NE(shown->status().message.find("plugin"), std::string::npos);
  show(write("one.boxvol", "density 0.5"));
  shown->setDensity("soot");
  step();
  EXPECT_EQ(shown->status().severity, PhSeverity::Warning);
  EXPECT_EQ(shown->shownSmoke(), nullptr);
  shown->setDensity("");
  EXPECT_TRUE(settle());
}

TEST_F(PhVolumeRenderer, LeavesNothingBehindWhenItGoes) {
  for (int i = 0; i < 12; ++i)
    write(std::format("s.{:03}.boxvol", i), "density 1");
  _codec->milliseconds = 20;
  show((folder / "s.000.boxvol").string());
  shown->play();
  step(0.05);
  // While they are being read.
  shown->setVolume({});
  step();
  EXPECT_EQ(shown->shownSmoke(), nullptr);
  auto *node = shown->node();
  node->removeComponent(shown.get());
  shown.reset();
  step();
}

TEST_F(PhVolumeRenderer, TheReelKeepsNoMoreThanItHasRoomFor) {
  PhVolumeReel::Plan plan;
  for (int i = 0; i < 20; ++i)
    plan.files.push_back(write(std::format("s.{:03}.boxvol", i), "density 1"));
  plan.request.blocks = {4, 4, 4};
  plan.request.density = "density";
  PhVolumeReel reel;
  reel.setPlan(plan);
  const auto wait = [&](size_t frame, bool isBackwards, bool goesRound) {
    const auto end =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (!reel.frame(frame, isBackwards, goesRound) &&
           std::chrono::steady_clock::now() < end)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    return reel.findFrame(frame) != nullptr;
  };
  ASSERT_TRUE(wait(0, false, false));
  const size_t each = reel.findFrame(0)->bytes.size();
  reel.setRoom(each * 6);
  for (size_t i = 0; i < 60; ++i) {
    ASSERT_TRUE(wait(i % 20, false, true));
    ASSERT_LE(reel.heldBytes(), each * 7);
  }
  // What is next is there already, and is not read again and again.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_TRUE(reel.findFrame(0) || reel.findFrame(1));
  const int reads = _codec->reads;
  for (int i = 0; i < 30; ++i) {
    reel.frame(19, false, true);
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  EXPECT_LE(_codec->reads, reads + 6);
}

TEST_F(PhVolumeRenderer, AllItsFilesComeInAsOneAsset) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  const fs::path from = folder / "from", into = folder / "into";
  fs::create_directories(from);
  fs::create_directories(into);
  for (int i = 1; i <= 4; ++i)
    std::ofstream(from / std::format("smoke.{:04}.boxvol", i)) << "density 1";
  std::string id;
  for (int i = 1; i <= 4; ++i) {
    const std::string file =
        (from / std::format("smoke.{:04}.boxvol", i)).string();
    EXPECT_TRUE(assets.importWouldReplace(file, into.string()).empty());
    const auto result = assets.importAsset(file, into.string());
    ASSERT_TRUE(result.succeeded);
    ASSERT_EQ(result.assets.size(), 1u);
    EXPECT_EQ(result.assets[0].asset.typeName, "VolumeResource");
    EXPECT_EQ(fs::path(result.assets[0].assetPath).filename(), "smoke.asset");
    if (id.empty())
      id = result.mainAssetId;
    EXPECT_EQ(result.mainAssetId, id) << "the same one";
  }
  EXPECT_TRUE(fs::exists(into / "smoke" / "smoke.0004.boxvol"));
  // Others of these names.
  for (int i = 1; i <= 4; ++i)
    std::ofstream(from / std::format("smoke.{:04}.boxvol", i))
        << "density 0.25";
  const std::string file = (from / "smoke.0002.boxvol").string();
  EXPECT_EQ(assets.importWouldReplace(file, into.string()).size(), 4u);
  const auto beside = assets.importBeside(file, into.string());
  ASSERT_TRUE(beside.succeeded);
  EXPECT_NE(beside.mainAssetId, id);
  EXPECT_TRUE(fs::exists(into / "smoke 1" / "smoke.0001.boxvol"));
}
