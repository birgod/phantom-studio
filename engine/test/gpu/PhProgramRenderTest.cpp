#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhShowClock.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <os/PhFilePath.hpp>
#include <resource/texture/PhTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhSceneInputComponent3d.hpp>
#include <scene/PhCameraFeed.hpp>
#include <scene/PhPointerRouting.hpp>
#include <scene/PhSceneDirector.hpp>
#include <scene/PhSceneProgram.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/PhSceneWiring.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhProgramLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhSceneInputLayerComponent.hpp>
#include "PhCanvasPixels.hpp"
#include <PhProject.hpp>

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

// What a Program layer shows of the scenes of a flow, and of two of them while
// one takes over. The flow is said by hand, and the scenes are stepped by hand:
// which has a picture when is the subject.
namespace {

constexpr int kSize = 32;
constexpr const char *kFlow = "flow";
constexpr PhColor kRed{1.0f, 0.0f, 0.0f, 1.0f};
constexpr PhColor kBlue{0.0f, 0.0f, 1.0f, 1.0f};

// A scene with a canvas, and what is on it.
struct Stage {
  std::string path;
  std::shared_ptr<PhSceneComposite> scene =
      std::make_shared<PhSceneComposite>();
  PhLayer *canvas = nullptr;

  Stage(const std::string &name, PhVector2f size, PhSceneColorMode mode)
      : path("scenes/" + name) {
    scene->setName(name);
    scene->setColorMode(mode);
    canvas = scene->rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->setSize(size);
    canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
  }
  PhLayer *add(const char *name) {
    auto *layer = canvas->addChild(std::make_unique<PhLayer>(name));
    layer->setSize(canvas->size());
    return layer;
  }
  void fill(const PhColor &color) {
    auto renderer = std::make_shared<PhRendererLayerComponent>();
    renderer->setTint(color);
    add("Fill")->addComponent(std::move(renderer));
  }
  PhScenePicture picture() const {
    return {.sceneId = scene->id(), .canvasId = canvas->id()};
  }
};

class PhProgramRender : public ::testing::Test {
protected:
  static void SetUpTestSuite() { isReady = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (isReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!isReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    make(PhSceneColorMode::Sdr8);
  }
  void TearDown() override {
    PhSceneProgram::forgetAll();
    drop();
  }

  void make(PhSceneColorMode mode, PhVector2f stage = {kSize, kSize}) {
    drop();
    red = std::make_unique<Stage>("Red", stage, PhSceneColorMode::Sdr8);
    red->fill(kRed);
    blue = std::make_unique<Stage>("Blue", stage, PhSceneColorMode::Sdr8);
    blue->fill(kBlue);
    show = std::make_unique<Stage>("Show", PhVector2f{kSize, kSize}, mode);
    auto *node = show->add("Program");
    auto layer = std::make_shared<PhProgramLayerComponent>();
    program = layer.get();
    node->addComponent(std::move(layer));
    node->addComponent(std::make_shared<PhRendererLayerComponent>());
    for (const Stage *each : {red.get(), blue.get(), show.get()}) {
      ASSERT_TRUE(scenes().registerScene(each->path, each->scene));
      ASSERT_TRUE(scenes().loadScene(each->scene->id()));
    }
  }
  void drop() {
    for (auto *each : {&show, &red, &blue})
      if (*each) {
        scenes().unregisterScene((*each)->path);
        each->reset();
      }
  }

  static PhSceneServer &scenes() {
    return PhEngine::instance().getSubsystem<PhSceneServer>();
  }
  static void step(const Stage &stage) {
    const auto runtime = scenes().findRuntimeForSceneId(stage.scene->id());
    ASSERT_NE(runtime, nullptr);
    runtime->update();
  }
  // The show asks, they draw, and the show has it.
  void stepAll() {
    step(*show);
    step(*red);
    step(*blue);
    step(*show);
  }

  // From one to the other, `done` of the way.
  static PhProgram change(const Stage &from, const Stage &to, PhTransition kind,
                          double done) {
    constexpr double kSeconds = 1000.0; // it stands still, as good as
    PhProgram all{.on = to.picture(), .before = from.picture()};
    all.change.look.kind = kind;
    all.change.easing = PhTweenEasing::Linear;
    all.change.duration = kSeconds;
    all.beginNs =
        PhShowClock::now() - static_cast<int64_t>(done * kSeconds * 1e9);
    return all;
  }
  static void publish(const PhProgram &what) {
    PhSceneProgram::publish(kFlow, "", what);
  }

  // The show's canvas, as an output has it.
  PhColor pixel(int x = kSize / 2, int y = kSize / 2) {
    return pixelOf(*show->scene, *show->canvas, x, y);
  }
  static PhColor pixelOf(PhSceneComposite &scene, PhLayer &canvas,
                         int x = kSize / 2, int y = kSize / 2) {
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    auto cb = gpu->device()->acquireCommandBuffer();
    EXPECT_TRUE(cb && cb->isValid());
    scene.beginRenderEpoch();
    scene.renderCanvases(*cb);
    const auto texture =
        canvas.getComponent<PhCanvasLayerComponent>()->sharedGpuTexture();
    PhImage image(kSize, kSize, PhImage::Format::RGBA8);
    EXPECT_TRUE(texture && phDownload8Bits(*cb, *texture, image.data()));
    cb->submit(/*waitForIdle=*/true);
    return image.getPixel(x, y);
  }
  static void expectIs(const PhColor &seen, const PhColor &wanted,
                       float off = 0.02f) {
    EXPECT_NEAR(seen.r, wanted.r, off);
    EXPECT_NEAR(seen.g, wanted.g, off);
    EXPECT_NEAR(seen.b, wanted.b, off);
  }

  static inline bool isReady = false;
  std::unique_ptr<Stage> red, blue, show;
  PhProgramLayerComponent *program = nullptr;
};

} // namespace

// Of a scene that stands still and has drawn all it had to long ago.
TEST_F(PhProgramRender, ItShowsACanvasOfAnotherScene) {
  for (int i = 0; i < 3; ++i)
    step(*red);
  publish({.on = red->picture()});
  stepAll();
  expectIs(pixel(), kRed);
  step(*show);
  EXPECT_FALSE(program->isChanging());
  EXPECT_FALSE(program->hasLiveContent()) << "it is drawn again for nothing";
  // No longer said, nothing is shown.
  PhSceneProgram::forgetAll();
  step(*show);
  EXPECT_LT(pixel().r, 0.02f);
}

TEST_F(PhProgramRender, TheLastStaysUntilTheNextHasAPicture) {
  publish({.on = red->picture()});
  stepAll();
  publish({.on = red->picture(), .next = blue->picture()});
  step(*show);
  EXPECT_EQ(PhSceneProgram::viewersOf(kFlow), std::vector{show->scene->id()});
  EXPECT_TRUE(PhSceneProgram::isInHand(kFlow, red->picture()));
  EXPECT_FALSE(PhSceneProgram::isInHand(kFlow, blue->picture()));
  // It was not waited for.
  publish(change(*red, *blue, PhTransition::Crossfade, 0.5));
  step(*show);
  expectIs(pixel(), kRed);
  step(*blue);
  step(*show);
  EXPECT_TRUE(PhSceneProgram::isInHand(kFlow, blue->picture()));
  EXPECT_GT(pixel().b, 0.2f);
}

TEST_F(PhProgramRender, OneGoesOverIntoTheOther) {
  for (const PhSceneColorMode mode :
       {PhSceneColorMode::Sdr8, PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
    SCOPED_TRACE(static_cast<int>(mode));
    make(mode);
    publish(change(*red, *blue, PhTransition::Crossfade, 0.5));
    stepAll();
    EXPECT_TRUE(program->isChanging());
    const PhColor middle = pixel();
    // Mixed as light in HDR, which is brighter on screen.
    const float half = mode == PhSceneColorMode::Hdr ? 0.73f : 0.5f;
    // And its brightest is toned down a little for 8 bits.
    const float off = mode == PhSceneColorMode::Hdr ? 0.05f : 0.03f;
    expectIs(middle, {half, 0.0f, half, 1.0f}, off);

    publish(change(*red, *blue, PhTransition::Crossfade, 0.0));
    step(*show);
    expectIs(pixel(), kRed, off);
    publish(change(*red, *blue, PhTransition::Crossfade, 2.0));
    step(*show);
    EXPECT_FALSE(program->isChanging());
    expectIs(pixel(), kBlue, off);
  }
}

TEST_F(PhProgramRender, APreviewShowsWhatWaitsToBeTaken) {
  program->setShows(PhProgramShows::Preview);
  publish({.on = red->picture()});
  stepAll();
  EXPECT_LT(pixel().r, 0.02f) << "nothing waits";
  EXPECT_TRUE(PhSceneProgram::viewersOf(kFlow).empty())
      << "the show goes out elsewhere";
  publish({.on = red->picture(), .next = blue->picture()});
  stepAll();
  expectIs(pixel(), kBlue);
  EXPECT_TRUE(PhSceneProgram::isInHand(kFlow, blue->picture()));
  publish({.on = blue->picture()});
  stepAll();
  EXPECT_LT(pixel().b, 0.02f) << "it was taken";
}

// A state of a flow that is a flow itself: what that one has on is shown, and
// how it goes over there.
TEST_F(PhProgramRender, AFlowWithinAFlowIsSeenThroughBoth) {
  const auto inner = [](const PhProgram &what) {
    PhSceneProgram::publish("inner", "", what);
  };
  const PhScenePicture within{.sceneId = "inner", .flowId = "inner"};
  publish({.next = within});
  step(*show);
  EXPECT_TRUE(PhSceneProgram::isInHand(kFlow, within))
      << "it has to begin to have one";
  inner({.next = red->picture()});
  stepAll();
  EXPECT_TRUE(PhSceneProgram::isInHand("inner", red->picture()));
  EXPECT_EQ(PhSceneProgram::viewersOf("inner"), std::vector{show->scene->id()});
  inner({.on = red->picture()});
  publish({.on = within});
  stepAll();
  expectIs(pixel(), kRed);
  inner(change(*red, *blue, PhTransition::Crossfade, 0.5));
  stepAll();
  expectIs(pixel(), {0.5f, 0.0f, 0.5f, 1.0f}, 0.03f);

  // Out of it, whatever it does.
  PhProgram out = change(*red, *blue, PhTransition::Crossfade, 0.5);
  out.before = within;
  inner({.on = red->picture()});
  publish(out);
  stepAll();
  expectIs(pixel(), {0.5f, 0.0f, 0.5f, 1.0f}, 0.03f);
  // One that has itself in it shows nothing, and ends.
  inner({.on = within});
  publish({.on = within});
  step(*show);
  EXPECT_TRUE(PhSceneProgram::find(kFlow)->on.isEmpty());
}

// To the right, as the angle has it: the new one is on the left first.
TEST_F(PhProgramRender, TheLookIsTheWays) {
  publish(change(*red, *blue, PhTransition::Wipe, 0.5));
  stepAll();
  expectIs(pixel(4, 16), kBlue);
  expectIs(pixel(28, 16), kRed);
}

// Twice as wide as tall, on a square: all of it, in a band across the middle,
// whether it is mixed or not.
TEST_F(PhProgramRender, AllOfAPictureIsSeen) {
  make(PhSceneColorMode::Sdr8, {2.0f * kSize, kSize});
  publish({.on = red->picture()});
  stepAll();
  expectIs(pixel(1, 16), kRed);
  expectIs(pixel(16, 9), kRed);
  EXPECT_LT(pixel(16, 4).r, 0.02f);
  EXPECT_LT(pixel(16, 27).r, 0.02f);
  publish(change(*red, *blue, PhTransition::Crossfade, 0.25));
  stepAll();
  EXPECT_GT(pixel(1, 16).r, 0.5f);
  EXPECT_LT(pixel(16, 4).r, 0.02f);
  EXPECT_LT(pixel(16, 27).r, 0.02f);
  EXPECT_EQ(program->layer()->size(), PhVector2f(kSize, kSize));
}

// Drawn in the layer's shape in the first place. Of another size, the last is
// shown until the camera has drawn one in it.
TEST_F(PhProgramRender, ItShowsACameraOfAScene) {
  auto studio = std::make_shared<PhScene3d>();
  studio->setClearColor({0.0f, 1.0f, 0.0f, 1.0f});
  auto camera = std::make_shared<PhCameraComponent3d>();
  const std::string cameraId = camera->id();
  studio->rootNode()
      ->addChild(std::make_unique<PhNode3d>("Eye"))
      ->addComponent(std::move(camera));
  const std::string path = "scenes/Studio";
  ASSERT_TRUE(scenes().registerScene(path, studio));
  ASSERT_TRUE(scenes().loadScene(studio->id()));
  const auto stepStudio = [&] {
    scenes().findRuntimeForSceneId(studio->id())->update();
  };
  const auto isGreen = [&] {
    const PhColor seen = pixel();
    return seen.g > 0.8f && seen.r < 0.1f && seen.b < 0.1f;
  };
  stepStudio();
  publish({.on = {.sceneId = studio->id(), .cameraId = cameraId}});
  step(*show);
  stepStudio();
  step(*show);
  EXPECT_TRUE(isGreen());
  EXPECT_EQ(program->shownSize(), PhVector2f(kSize, kSize));

  program->layer()->setSize({kSize, kSize / 2});
  step(*show);
  EXPECT_TRUE(isGreen()) << "nothing while the new size is drawn";
  stepStudio();
  step(*show);
  step(*show);
  EXPECT_TRUE(isGreen());
  EXPECT_EQ(program->shownSize(), PhVector2f(kSize, kSize / 2));
  PhSceneProgram::forgetAll();
  step(*show);
  scenes().unregisterScene(path);
}

// It cannot, and nobody waits for it to.
TEST_F(PhProgramRender, ItDoesNotShowItsOwnScene) {
  publish({.on = show->picture()});
  stepAll();
  EXPECT_LT(pixel().r, 0.02f);
  EXPECT_TRUE(PhSceneProgram::isInHand(kFlow, show->picture()));
}

// A camera on a canvas of another scene, shown letterboxed: the picture's upper
// half is the camera's.
TEST_F(PhProgramRender, APointerGoesThroughIt) {
  make(PhSceneColorMode::Sdr8, {2.0f * kSize, kSize});
  PhCameraFeed::publishCameras("board",
                               {{"eye", "board", "Board / Eye", "", 100, 100,
                                 /*pointable=*/true}});
  auto *eye = red->canvas->addChild(std::make_unique<PhLayer>("Eye"));
  eye->setSize({2.0f * kSize, 0.5f * kSize});
  eye->setPosition({0.0f, 0.25f * kSize});
  auto camera = std::make_shared<PhCameraSourceLayerComponent>();
  camera->setSourceCamera("eye");
  eye->addComponent(std::move(camera));
  publish({.on = red->picture()});
  stepAll();
  step(*show);

  const std::string &scene = show->scene->id();
  const std::string &canvas = show->canvas->id();
  // Its band is 8 to 24 down, the camera 8 to 16.
  const auto route = PhPointerRoutes::resolve(scene, canvas, 8.0f, 12.0f);
  ASSERT_TRUE(route);
  EXPECT_EQ(route->cameraId, "eye");
  EXPECT_NEAR(route->pictureUv(8.0f, 12.0f).x(), 0.25f, 1e-4f);
  EXPECT_NEAR(route->pictureUv(8.0f, 12.0f).y(), 0.5f, 1e-4f);
  EXPECT_FALSE(PhPointerRoutes::resolve(scene, canvas, 8.0f, 20.0f));
  EXPECT_FALSE(PhPointerRoutes::resolve(scene, canvas, 8.0f, 4.0f));
  PhCameraFeed::forgetScene("board");
}

// A Scene Input has the picture it is wired to, as a Program has that of a
// state.
class PhSceneInputRender : public PhProgramRender {
protected:
  void TearDown() override {
    PhSceneWiring::publish({});
    PhProgramRender::TearDown();
  }
  // In the place of the Program.
  void take(PhVector2f stage = {kSize, kSize}) {
    make(PhSceneColorMode::Sdr8, stage);
    auto *node = show->canvas->children().front();
    node->removeComponent(program);
    program = nullptr;
    auto layer = std::make_shared<PhSceneInputLayerComponent>();
    input = layer.get();
    node->addComponent(std::move(layer));
  }
  void wire(const PhScenePicture &picture) {
    PhSceneWiring::publish({{show->scene->id(), input->id(), picture}});
  }
  PhSceneInputLayerComponent *input = nullptr;
};

TEST_F(PhSceneInputRender, ItShowsWhatItIsWiredTo) {
  take();
  stepAll();
  EXPECT_LT(pixel().r, 0.02f) << "nothing is";
  wire(red->picture());
  stepAll();
  expectIs(pixel(), kRed);
  step(*show); // which says what it had after the last
  EXPECT_TRUE(PhSceneWiring::isInHand(show->scene->id()));

  // The last stays until there is one of the next.
  wire(blue->picture());
  step(*show);
  expectIs(pixel(), kRed);
  EXPECT_FALSE(PhSceneWiring::isInHand(show->scene->id()));
  step(*blue);
  step(*show);
  expectIs(pixel(), kBlue);
  step(*show);
  EXPECT_TRUE(PhSceneWiring::isInHand(show->scene->id()));

  wire(show->picture());
  stepAll();
  EXPECT_LT(pixel().b, 0.02f) << "its own scene";
  PhSceneWiring::publish({});
  step(*show);
  EXPECT_LT(pixel().b, 0.02f);
}

// Twice as wide as tall, on a square.
TEST_F(PhSceneInputRender, ItFitsAsItIsToldTo) {
  take({2.0f * kSize, kSize});
  auto *right = red->canvas->addChild(std::make_unique<PhLayer>("Right"));
  right->setSize({0.5f * kSize, kSize});
  right->setPosition({0.75f * kSize, 0.0f}); // of its middle
  auto renderer = std::make_shared<PhRendererLayerComponent>();
  renderer->setTint(kBlue);
  right->addComponent(std::move(renderer));
  wire(red->picture());
  using Fit = PhSceneInputLayerComponent::FitMode;
  input->setFitMode(Fit::Stretch);
  stepAll();
  expectIs(pixel(16, 2), kRed);
  expectIs(pixel(30, 2), kBlue);
  input->setFitMode(Fit::Fit);
  stepAll();
  EXPECT_LT(pixel(16, 2).r, 0.02f);
  expectIs(pixel(16, 16), kRed);
  expectIs(pixel(30, 16), kBlue);
  // The middle of it: its last quarter is cut off.
  input->setFitMode(Fit::Fill);
  stepAll();
  expectIs(pixel(16, 2), kRed);
  expectIs(pixel(30, 16), kRed);
}

// A wall of a stage, which a camera looks at, as large as its picture.
TEST_F(PhSceneInputRender, AScreenInA3dSceneShowsItToo) {
  auto studio = std::make_shared<PhScene3d>();
  auto camera = std::make_shared<PhCameraComponent3d>();
  const std::string cameraId = camera->id();
  auto *eye = studio->rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  eye->transform().setPosition({0.0f, 0.0f, -2.0f});
  eye->addComponent(std::move(camera));
  auto *wall = studio->rootNode()->addChild(std::make_unique<PhNode3d>("Wall"));
  wall->transform().setScale({20.0f, 20.0f, 1.0f});
  auto screen = std::make_shared<PhSceneInputComponent3d>();
  const std::string screenId = screen->id();
  wall->addComponent(std::move(screen));
  const std::string path = "scenes/Studio";
  ASSERT_TRUE(scenes().registerScene(path, studio));
  ASSERT_TRUE(scenes().loadScene(studio->id()));
  publish({.on = {.sceneId = studio->id(), .cameraId = cameraId}});
  const auto seenOf = [&](const Stage &stage) {
    PhSceneWiring::publish({{studio->id(), screenId, stage.picture()}});
    for (int i = 0; i < 4; ++i) {
      scenes().findRuntimeForSceneId(studio->id())->update();
      stepAll();
    }
    return pixel();
  };
  // As bright as the 3D scene has what is brightest.
  expectIs(seenOf(*red), kRed, 0.1f);
  expectIs(seenOf(*blue), kBlue, 0.1f);
  PhSceneProgram::forgetAll();
  step(*show);
  scenes().unregisterScene(path);
}

// As through a Program. Cut to the layer, its left edge is a quarter into what
// the camera sees.
TEST_F(PhSceneInputRender, APointerGoesThroughIt) {
  take({2.0f * kSize, kSize});
  input->setFitMode(PhSceneInputLayerComponent::FitMode::Fill);
  PhCameraFeed::publishCameras("board",
                               {{"eye", "board", "Board / Eye", "", 100, 100,
                                 /*pointable=*/true}});
  auto *eye = red->canvas->addChild(std::make_unique<PhLayer>("Eye"));
  eye->setSize({2.0f * kSize, kSize});
  auto camera = std::make_shared<PhCameraSourceLayerComponent>();
  camera->setSourceCamera("eye");
  eye->addComponent(std::move(camera));
  wire(red->picture());
  stepAll();
  step(*show);
  const auto route = PhPointerRoutes::resolve(show->scene->id(),
                                              show->canvas->id(), 0.0f, 16.0f);
  ASSERT_TRUE(route);
  EXPECT_EQ(route->cameraId, "eye");
  EXPECT_NEAR(route->pictureUv(0.0f, 16.0f).x(), 0.25f, 1e-4f);
  EXPECT_NEAR(route->pictureUv(0.0f, 16.0f).y(), 0.5f, 1e-4f);
  PhCameraFeed::forgetScene("board");
}

// All of it as a show has it: a project, a flow of two states, and the Program
// in a scene that is always on. What the states play in is opened by the flow,
// and closed after.
TEST_F(PhProgramRender, AShowGoesOverFromStateToState) {
  namespace fs = std::filesystem;
  using Clock = std::chrono::steady_clock;
  using namespace std::chrono_literals;
  drop();
  auto &engine = PhEngine::instance();
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &director = engine.getSubsystem<PhSceneDirector>();
  const fs::path oldRoot = PhFilePath::assetsRoot();
  const fs::path root = fs::temp_directory_path() / "PhProgramRenderTest";
  fs::remove_all(root);
  fs::create_directories(root / "assets");
  ASSERT_TRUE(PhProject::create(PhFilePath::toUtf8(root), "Show"));
  ASSERT_NE(engine.openProject(PhFilePath::toUtf8(root / "phantom.toml")),
            nullptr);
  const auto path = [&](const std::string &name) {
    return PhFilePath::toUtf8(root / "assets" / (name + ".asset"));
  };
  const auto asset = [&](const std::string &name, const PhColor *color) {
    EXPECT_TRUE(assets.createAsset("SceneComposite", path(name)));
    const std::string id = scenes().openSceneAsset(path(name));
    scenes().findRuntimeForSceneId(id)->runTaskSync([&](PhScene &scene) {
      auto &composite = dynamic_cast<PhSceneComposite &>(scene);
      auto *canvas =
          composite.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
      canvas->setSize({kSize, kSize});
      canvas->addComponent(std::make_shared<PhCanvasLayerComponent>());
      auto *layer = canvas->addChild(std::make_unique<PhLayer>("Layer"));
      layer->setSize({kSize, kSize});
      auto renderer = std::make_shared<PhRendererLayerComponent>();
      if (color)
        renderer->setTint(*color);
      else
        layer->addComponent(std::make_shared<PhProgramLayerComponent>());
      layer->addComponent(std::move(renderer));
    });
    EXPECT_TRUE(scenes().saveSceneAsset(path(name)));
    EXPECT_TRUE(scenes().unregisterScene(path(name)));
    return assets.assetByPath(path(name)).id;
  };
  PhSceneFlowPlan plan;
  plan.states = {{.id = "1", .name = "One", .scenes = {asset("Red", &kRed)}},
                 {.id = "2", .name = "Two", .scenes = {asset("Blue", &kBlue)}}};
  plan.alwaysOn = {asset("Wall", nullptr)};
  PhSceneFlowWay &way = plan.ways.emplace_back();
  way.id = "way";
  way.from = {"1"};
  way.to = {"2"};
  way.change.look.kind = PhTransition::Crossfade;
  way.change.easing = PhTweenEasing::Linear;
  way.change.duration = 1.0;

  const auto until = [&](const std::function<bool()> &isSo) {
    for (const auto end = Clock::now() + 20s; !isSo();) {
      if (Clock::now() > end)
        return false;
      engine.update();
      std::this_thread::sleep_for(2ms);
    }
    return true;
  };
  const auto seen = [&] {
    PhColor color;
    const auto runtime =
        scenes().findRuntimeForSceneId(scenes().getSceneId(path("Wall")));
    if (!runtime)
      return color;
    runtime->runTaskSync([&](PhScene &scene) {
      auto &composite = dynamic_cast<PhSceneComposite &>(scene);
      color = pixelOf(composite, *composite.canvases().front());
    });
    return color;
  };
  director.begin(kFlow, "Show", plan);
  director.enter(kFlow, "1");
  ASSERT_TRUE(until([&] { return seen().r > 0.95f; }));
  director.goTo("Two", kFlow);
  const auto asked = Clock::now();
  ASSERT_TRUE(until([&] { return director.find(kFlow)->stateId == "2"; }));
  // Not by waiting in vain for a picture of a scene that does not play yet.
  EXPECT_LT(Clock::now() - asked, 2s);
  bool wasMixed = false;
  float last = 0.0f;
  ASSERT_TRUE(until([&] {
    const PhColor color = seen();
    EXPECT_GE(color.b, last - 0.02f) << "it went back";
    EXPECT_GT(color.r + color.b, 0.9f) << "a frame of nothing";
    last = color.b;
    wasMixed = wasMixed || (color.r > 0.2f && color.b > 0.2f);
    return director.find(kFlow)->phase == PhSceneFlowPhase::Settled;
  }));
  EXPECT_TRUE(wasMixed);
  until([&] { return seen().b > 0.95f; });
  expectIs(seen(), kBlue);
  director.end(kFlow);
  until([&] { return !director.isBusy(); });
  engine.closeProject();
  PhFilePath::setAssetsRoot(oldRoot);
  std::error_code ignored;
  fs::remove_all(root, ignored);
}
