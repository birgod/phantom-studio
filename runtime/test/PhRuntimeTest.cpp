#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhProvided.hpp>
#include <gpu/PhGpuServer.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphArchive.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/nodes/network/PhWebhookReceiveNode.hpp>
#include <graph/nodes/text/PhFormatTextNode.hpp>
#include <graph/nodes/time/PhDelayNode.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpClient.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhShowGroup.hpp>
#include <network/PhTcpListener.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePack.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhPackKey.hpp>
#include <os/PhProcess.hpp>
#include <output/PhMovieRenderServer.hpp>
#include <plugin/PhPluginServer.hpp>
#include <plugin/PhPluginSettings.hpp>
#include <plugin/PhProjectExport.hpp>
#include <resource/graph/PhGeometryGraphResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <resource/network/PhWebhookReceiverResource.hpp>
#include <scene/2d/PhNode2d.hpp>
#include <scene/2d/PhScene2d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/PhComponent.hpp>
#include <scene/PhLaunchSettings.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/PhSceneFlow.hpp>
#include <scene/graph/nodes/states/PhSceneFlowNodes.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhArchiveFile.hpp>
#include <settings/PhSettingsServer.hpp>
#include <PhProject.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <future>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// The runtime as a process: it plays what the project opens at launch until it
// is told to stop, and says by its exit code why it did not.
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

std::string executable(const std::string &name) {
#ifdef _WIN32
  return PhFilePath::toUtf8(PhFilePath::exeRoot() / (name + ".exe"));
#else
  return PhFilePath::toUtf8(PhFilePath::exeRoot() / name);
#endif
}

// Where an exported application has its program, and what is exe:// to that.
fs::path programOf(const fs::path &out, const std::string &name) {
#ifdef __APPLE__
  const fs::path bundle = PhFilePath::fromUtf8(name + ".app");
  return out / bundle / "Contents" / "MacOS" / PhFilePath::fromUtf8(name);
#else
  return out / PhFilePath::fromUtf8(executable(name)).filename();
#endif
}
fs::path filesOf(const fs::path &out,
                 [[maybe_unused]] const std::string &name) {
#ifdef __APPLE__
  return out / PhFilePath::fromUtf8(name + ".app") / "Contents" / "Resources";
#else
  return out;
#endif
}

class PhRuntimeTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("PhRuntimeTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "project" / "assets");
  }
  void TearDown() override { fs::remove_all(root); }

  // A project with a graph scene saved playing; `launch` names it as what the
  // project runs at launch.
  void makeProject(bool launch) {
    auto &engine = PhEngine::instance();
    const std::string project =
        PhFilePath::toUtf8(root / "project" / "phantom.toml");
    ASSERT_TRUE(
        PhProject::create(PhFilePath::toUtf8(root / "project"), "Show"));
    ASSERT_NE(engine.openProject(project), nullptr);
    auto *assets = engine.findSubsystem<PhAssetServer>();
    auto *scenes = engine.findSubsystem<PhSceneServer>();
    const std::string scene =
        PhFilePath::toUtf8(root / "project" / "assets" / "Show.asset");
    ASSERT_TRUE(assets->createAsset("GraphScene", scene));
    const std::string sceneId = scenes->openSceneAsset(scene);
    if (launchFps > 0.0f)
      scenes->findRuntimeForSceneId(sceneId)->runTaskSync([this](PhScene &it) {
        it.setFrameRate(PhFrameRate::Fps_Custom);
        it.setCustomFrameRate(launchFps);
      });
    scenes->findRuntimeForSceneId(sceneId)->start();
    ASSERT_TRUE(scenes->saveSceneAsset(scene));
    scenes->unregisterScene(scene);
    auto *launchSettings = PhSettingsServer::section<PhLaunchSettings>();
    ASSERT_NE(launchSettings, nullptr);
    launchSettings->scenes.clear();
    if (launch)
      launchSettings->scenes = {"assets://Show.asset"};
    auto *settings = engine.findSubsystem<PhSettingsServer>();
    settings->saveScope(PhSettingsScope::Project);
  }

  bool start(PhProcess &process, std::vector<std::string> args,
             const std::string &program = "PhantomRuntime",
             std::vector<PhProcess::EnvVar> environment = {}) {
    args.push_back("--user-dir");
    args.push_back(PhFilePath::toUtf8(root / "user"));
    // A test's own replace these.
    for (PhProcess::EnvVar fallback :
         {PhProcess::EnvVar{"SDL_VIDEO_DRIVER", "offscreen"},
          PhProcess::EnvVar{"SDL_AUDIO_DRIVER", "dummy"}})
      if (std::ranges::find(environment, fallback.first,
                            &PhProcess::EnvVar::first) == environment.end())
        environment.push_back(std::move(fallback));
    return process.start(executable(program), args, environment);
  }

  // Runs the launch scene as `args` and `environment` say, and stops it.
  // Returns its log; `code` is how it exited.
  std::string runShow(std::vector<std::string> args,
                      std::vector<PhProcess::EnvVar> environment, int &code) {
    makeProject(true);
    args.insert(args.begin(), PhFilePath::toUtf8(root / "project"));
    PhProcess process;
    if (!start(process, args, "PhantomRuntime", environment)) {
      code = -3;
      return {};
    }
    std::string seen;
    if (waitForLine(process, "PhantomRuntime: running", 120s, seen))
      EXPECT_TRUE(process.interrupt());
    code = exitCode(process);
    std::string line;
    while (process.readLineFor(line, 100ms))
      seen += line + "\n";
    return seen;
  }

  // Lines of its log until one holds `text`, or `timeout` passes.
  static bool waitForLine(PhProcess &process, const std::string &text,
                          std::chrono::milliseconds timeout,
                          std::string &seen) {
    const auto until = std::chrono::steady_clock::now() + timeout;
    std::string line;
    while (std::chrono::steady_clock::now() < until)
      if (process.readLineFor(line, 200ms)) {
        seen += line + "\n";
        if (line.find(text) != std::string::npos)
          return true;
      } else if (!process.isRunning())
        return false;
    return false;
  }

  static int exitCode(PhProcess &process) {
    int code = -1;
    if (!process.waitForFinished(60s, code)) {
      process.terminate();
      process.wait();
      return -2;
    }
    return code;
  }

  fs::path root;
  float launchFps = 0.0f; // of its launch scene; 0: as scenes are made
};

} // namespace

// What an application of macOS finds its other parts by is the name of this
// folder (PhProjectExport's copyRuntime).
TEST(PhExeRoot, IsNamedAsAFolderIs) {
  EXPECT_TRUE(PhFilePath::exeRoot().has_filename());
}

TEST_F(PhRuntimeTest, RunsTheLaunchScenesUntilToldToStop) {
  makeProject(true);
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project")}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  EXPECT_NE(seen.find("(1 scene)"), std::string::npos) << seen;
  // Still running a moment later: nothing ends it but being asked.
  std::this_thread::sleep_for(500ms);
  EXPECT_TRUE(process.isRunning());
  EXPECT_TRUE(process.interrupt());
  EXPECT_TRUE(waitForLine(process, "PhantomRuntime: stopping", 60s, seen))
      << seen;
  EXPECT_EQ(exitCode(process), 0) << seen;
}

TEST_F(PhRuntimeTest, FollowsTheMachineThatLeadsTheShow) {
  PhShowGroup::Options options;
  options.role = PhShowRole::Leader;
  options.name = "Stage";
  options.passphrase = "swan";
  PhShowGroup leader(options);
  makeProject(true);
  PhProcess process;
  ASSERT_TRUE(
      start(process, {PhFilePath::toUtf8(root / "project"), "--machine", "Left",
                      "--follow", "--secret", "show-group=swan"}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "following 'Stage'", 120s, seen)) << seen;
  // It says how it is doing, once its scene plays and its clock is known.
  PhShowMachine left;
  const auto until = std::chrono::steady_clock::now() + 60s;
  while (std::chrono::steady_clock::now() < until &&
         (left.condition.scenes == 0 || left.condition.fps < 1.0f ||
          left.clockMs < 0.0)) {
    std::this_thread::sleep_for(50ms);
    for (const PhShowMachine &machine : leader.machines())
      if (machine.name == "Left")
        left = machine;
  }
  EXPECT_EQ(left.condition.project, "Show");
  EXPECT_EQ(left.condition.scenes, 1);
  EXPECT_GE(left.clockMs, 0.0);
  EXPECT_LT(left.clockMs, 5.0);
  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}

// What went wrong in the night is in the log in the morning.
TEST_F(PhRuntimeTest, WritesTheSlowFramesIntoItsLogWhenAsked) {
  // A frame of a microsecond is too short for anything.
  launchFps = 1'000'000.0f;
  makeProject(true);
  PhProcess process;
  ASSERT_TRUE(start(
      process, {PhFilePath::toUtf8(root / "project"), "--log-slow-frames"}));
  std::string seen;
  EXPECT_TRUE(waitForLine(process, "Slow: Show: ", 120s, seen)) << seen;
  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}

TEST_F(PhRuntimeTest, AProjectThatRunsNothingSaysSo) {
  makeProject(false);
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project")}));
  std::string seen;
  waitForLine(process, "nothing to run", 120s, seen);
  EXPECT_EQ(exitCode(process), 2) << seen;
}

TEST_F(PhRuntimeTest, ASceneNamedOnTheCommandLineRunsInstead) {
  makeProject(false);
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"), "--scene",
                              "Show.asset"}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}

// A machine with no display -- a server, a box in a rack, CI -- still runs
// the show: SDL's offscreen driver stands in, and the outputs show nowhere.
TEST_F(PhRuntimeTest, WithoutADisplayTheShowStillRuns) {
  int code = -1;
  const std::string seen =
      runShow({}, {{"SDL_VIDEO_DRIVER", "no-such-display"}}, code);
  EXPECT_NE(seen.find("PhantomRuntime: running"), std::string::npos) << seen;
  EXPECT_NE(seen.find("no display"), std::string::npos) << seen;
  EXPECT_EQ(code, 0) << seen;
}

// The launch scene into numbered pictures, and out: a canvas, then the camera
// of a 3D scene.
TEST_F(PhRuntimeTest, RendersAShowIntoAFileAndStops) {
  makeProject(false);
  auto &engine = PhEngine::instance();
  if (!engine.getSubsystem<PhGpuServer>().device())
    GTEST_SKIP() << "no GPU";
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const auto makeScene = [&](const char *type, const char *name, auto fill) {
    const std::string path =
        PhFilePath::toUtf8(root / "project" / "assets" / name);
    ASSERT_TRUE(assets.createAsset(type, path));
    auto runtime = scenes.findRuntimeForSceneId(scenes.openSceneAsset(path));
    ASSERT_NE(runtime, nullptr);
    ASSERT_TRUE(runtime->runTaskSync([&](PhScene &scene) { fill(scene); }));
    ASSERT_TRUE(scenes.saveSceneAsset(path));
    runtime.reset();
    scenes.unregisterScene(path);
  };
  makeScene("SceneComposite", "Canvas.asset", [](PhScene &scene) {
    auto &composite = dynamic_cast<PhSceneComposite &>(scene);
    auto *node =
        composite.rootLayer()->addChild(std::make_unique<PhLayer>("Wall"));
    node->setSize({64.0f, 32.0f});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    canvas->setBackgroundColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    node->addComponent(canvas);
  });
  makeScene("Scene3d", "Room.asset", [](PhScene &scene) {
    auto &room = dynamic_cast<PhScene3d &>(scene);
    room.setClearColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
    room.rootNode()
        ->addChild(std::make_unique<PhNode3d>("Eye"))
        ->addComponent(std::make_shared<PhCameraComponent3d>());
  });

  const auto render = [&](std::vector<std::string> args, std::string &seen) {
    args.insert(args.begin(), PhFilePath::toUtf8(root / "project"));
    PhProcess process;
    EXPECT_TRUE(start(process, args));
    waitForLine(process, "Render", 120s, seen);
    const int code = exitCode(process);
    std::string line;
    while (process.readLineFor(line, 100ms))
      seen += line + "\n";
    return code;
  };
  std::string seen;
  const std::string wall = PhFilePath::toUtf8(root / "out" / "wall.png");
  EXPECT_EQ(render({"--scene", "Canvas.asset", "--view", "Wall", "--render",
                    wall, "--duration", "0.5", "--fps", "29.97"},
                   seen),
            0)
      << seen;
  EXPECT_NE(seen.find("frame 15/15"), std::string::npos) << seen;
  EXPECT_NE(seen.find("Rendered 15 frames, 64x32 at 29.97 fps"),
            std::string::npos)
      << seen;
  PhImage image;
  ASSERT_TRUE(
      PhReadImage(PhFilePath::toUtf8(root / "out" / "wall.0014.png"), image));
  EXPECT_EQ(image.width(), 64);
  EXPECT_GT(image.data()[0], 240);
  EXPECT_LT(image.data()[1], 20);
  EXPECT_FALSE(fs::exists(root / "out" / "wall.0015.png"));

  seen.clear();
  const std::string room = PhFilePath::toUtf8(root / "out" / "room.png");
  EXPECT_EQ(render({"--scene", "Room.asset", "--render", room, "--duration",
                    "0.1", "--fps", "30", "--size", "80x40"},
                   seen),
            0)
      << seen;
  ASSERT_TRUE(
      PhReadImage(PhFilePath::toUtf8(root / "out" / "room.0002.png"), image));
  EXPECT_EQ(image.width(), 80);
  EXPECT_EQ(image.height(), 40);

  // Each frame the mean of several, in the time of one.
  seen.clear();
  EXPECT_EQ(render({"--scene", "Room.asset", "--render", room, "--duration",
                    "0.1", "--fps", "30", "--size", "80x40", "--samples", "4",
                    "--shutter", "90"},
                   seen),
            0)
      << seen;
  EXPECT_NE(seen.find("Rendered 3 frames"), std::string::npos) << seen;

  // With a renderer that no plugin brings.
  seen.clear();
  EXPECT_NE(
      render({"--scene", "Room.asset", "--render", room, "--duration", "0.1",
              "--renderer", "Nobody", "--rays", "8", "--no-denoise"},
             seen),
      0);
  EXPECT_NE(seen.find("no renderer 'Nobody'"), std::string::npos) << seen;

  // Of several scenes the canvas, wherever it stands; a camera by its name.
  const std::string both = PhFilePath::toUtf8(root / "out" / "both.png");
  const auto ofBoth = [&](std::vector<std::string> more) {
    std::vector<std::string> args{"--scene",      "Room.asset", "--scene",
                                  "Canvas.asset", "--render",   both,
                                  "--duration",   "0.1",        "--fps",
                                  "30",           "--size",     "64x32"};
    args.insert(args.end(), more.begin(), more.end());
    seen.clear();
    EXPECT_EQ(render(args, seen), 0) << seen;
    EXPECT_TRUE(
        PhReadImage(PhFilePath::toUtf8(root / "out" / "both.0002.png"), image));
    return image.isValid() ? int(image.data()[0]) : -1;
  };
  EXPECT_GT(ofBoth({}), 240);
  EXPECT_LT(ofBoth({"--view", "Eye"}), 20);

  // With other values than the project's files have, which stay as they are.
  seen.clear();
  EXPECT_EQ(render({"--scene", "Canvas.asset", "--render", wall, "--duration",
                    "0.1", "--set", "Wall.backgroundColor=[0, 0, 1]", "--set",
                    "Wall.size = [32, 16]", "--boxes", "--still",
                    PhFilePath::toUtf8(root / "out" / "still.png")},
                   seen),
            0)
      << seen;
  ASSERT_TRUE(
      PhReadImage(PhFilePath::toUtf8(root / "out" / "still.png"), image));
  EXPECT_EQ(image.width(), 32);
  EXPECT_LT(image.data()[0], 20);
  EXPECT_GT(image.data()[2], 240);
  EXPECT_TRUE(fs::exists(root / "out" / "wall_boxes.json"));
  seen.clear();
  EXPECT_EQ(render({"--scene", "Canvas.asset", "--render", wall, "--duration",
                    "0.1", "--set", "Wall.colour=1"},
                   seen),
            1);
  EXPECT_NE(seen.find("no property colour"), std::string::npos) << seen;

  // Over and over, two at a time.
  seen.clear();
  EXPECT_EQ(render({"--scene", "Canvas.asset", "--render", wall, "--duration",
                    "0.1", "--fps", "30", "--vary",
                    "Wall.backgroundColor = #ff0000, #00ff00", "--vary",
                    "Wall.opacity = 0.5..1 x 2", "--at-once", "2"},
                   seen),
            0)
      << seen;
  EXPECT_NE(seen.find("Rendered 4 of 4 movies"), std::string::npos) << seen;
  EXPECT_NE(seen.find("frame 12/12"), std::string::npos) << seen;
  ASSERT_TRUE(PhReadImage(
      PhFilePath::toUtf8(root / "out" / "wall" / "wall_004.0002.png"), image));
  EXPECT_LT(image.data()[0], 20);
  EXPECT_GT(image.data()[1], 240);
  ASSERT_TRUE(PhReadImage(
      PhFilePath::toUtf8(root / "out" / "wall" / "wall_overview.png"), image));
  {
    std::ifstream table(root / "out" / "wall" / "wall_values.csv");
    std::string line;
    std::getline(table, line);
    EXPECT_EQ(line, "movie,Wall.backgroundColor,Wall.opacity,result");
    std::getline(table, line);
    EXPECT_EQ(line, "wall_001.png,#ff0000,0.5,ok");
  }
  for (const auto &each : fs::directory_iterator(root / "out" / "wall"))
    EXPECT_FALSE(each.path().filename().string().starts_with('.'))
        << each.path();
  // What goes wrong in the first goes wrong in all.
  seen.clear();
  EXPECT_EQ(render({"--scene", "Canvas.asset", "--render", wall, "--duration",
                    "0.1", "--vary", "Wall.colour = 1..9 x 9"},
                   seen),
            1);
  EXPECT_NE(seen.find("no property colour"), std::string::npos) << seen;

  // What cannot be drawn says why, and that it was not.
  seen.clear();
  EXPECT_EQ(
      render({"--scene", "Show.asset", "--render", room, "--duration", "1"},
             seen),
      1);
  EXPECT_NE(seen.find("there is no canvas or camera"), std::string::npos)
      << seen;
}

// Asked for from a program that goes on working: one after another, stopped
// when told to, and each says how it went.
TEST_F(PhRuntimeTest, RendersInTheBackgroundOneAfterAnother) {
  makeProject(false);
  auto &engine = PhEngine::instance();
  if (!engine.getSubsystem<PhGpuServer>().device())
    GTEST_SKIP() << "no GPU";
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  auto &renders = engine.getSubsystem<PhMovieRenderServer>();
  const std::string path =
      PhFilePath::toUtf8(root / "project" / "assets" / "Canvas.asset");
  ASSERT_TRUE(
      engine.getSubsystem<PhAssetServer>().createAsset("SceneComposite", path));
  auto runtime = scenes.findRuntimeForSceneId(scenes.openSceneAsset(path));
  ASSERT_NE(runtime, nullptr);
  ASSERT_TRUE(runtime->runTaskSync([](PhScene &scene) {
    auto *node = dynamic_cast<PhSceneComposite &>(scene).rootLayer()->addChild(
        std::make_unique<PhLayer>("Wall"));
    node->setSize({64.0f, 32.0f});
    node->addComponent(std::make_shared<PhCanvasLayerComponent>());
  }));
  ASSERT_TRUE(scenes.saveSceneAsset(path));

  const auto views = renders.views(path);
  ASSERT_EQ(views.size(), 1u);
  EXPECT_EQ(views[0].name, "Wall");
  EXPECT_EQ(views[0].width, 64);
  PhMovieRenderSettings settings = renders.settingsFor(path);
  EXPECT_EQ(settings.scenes, std::vector<std::string>{path});
  EXPECT_EQ(settings.duration, 10.0);
  runtime.reset();
  scenes.unregisterScene(path);

  std::vector<uint64_t> told;
  const auto connection =
      renders.changed().connect([&](const PhMovieRenderChangedEvent &event) {
        told.push_back(event.jobId);
      });
  const auto waitUntil = [&](auto done) {
    const auto until = std::chrono::steady_clock::now() + 120s;
    while (!done() && std::chrono::steady_clock::now() < until) {
      engine.update();
      std::this_thread::sleep_for(5ms);
    }
    return done();
  };

  // More than anyone waits for: it is there to be stopped.
  settings.view = views[0].id;
  settings.file = "out/long.png";
  settings.duration = 100'000.0;
  const uint64_t endless = renders.render(settings);
  settings.file = "out/short.png";
  settings.duration = 0.5;
  settings.frameRate = PhFrameRatio{30000, 1001};
  settings.width = 48;
  settings.height = 24;
  const uint64_t brief = renders.render(settings);
  const uint64_t unwanted = renders.render(settings);
  renders.stop(unwanted);
  EXPECT_EQ(renders.findJob(unwanted).state, PhMovieRenderState::Stopped);
  EXPECT_TRUE(waitUntil([&] { return renders.findJob(endless).frame > 0; }))
      << renders.findJob(endless).result.message;
  EXPECT_EQ(renders.findJob(brief).state, PhMovieRenderState::Waiting);
  renders.stop(endless);
  EXPECT_TRUE(waitUntil([&] { return !renders.isRendering(); }));

  const PhMovieRenderJob stopped = renders.findJob(endless);
  EXPECT_EQ(stopped.state, PhMovieRenderState::Stopped)
      << stopped.result.message;
  EXPECT_NE(stopped.result.message.find("Stopped there"), std::string::npos)
      << stopped.result.message;
  const PhMovieRenderJob done = renders.findJob(brief);
  EXPECT_EQ(done.state, PhMovieRenderState::Done) << done.result.message;
  EXPECT_EQ(done.frame, 15);
  EXPECT_EQ(done.frames, 15);
  EXPECT_NE(done.result.message.find("48x24 at 29.97 fps"), std::string::npos)
      << done.result.message;
  EXPECT_TRUE(fs::exists(root / "project" / "out" / "short.0014.png"));
  EXPECT_FALSE(fs::exists(root / "project" / "out" / "short.0015.png"));
  EXPECT_TRUE(
      waitUntil([&] { return std::ranges::find(told, brief) != told.end(); }));

  // What the program itself found wrong comes back as its reason.
  settings.view = "No Such Wall";
  const uint64_t nowhere = renders.render(settings);
  EXPECT_TRUE(waitUntil([&] { return !renders.isRendering(); }));
  EXPECT_EQ(renders.findJob(nowhere).state, PhMovieRenderState::Failed);
  EXPECT_NE(renders.findJob(nowhere).result.message.find("No Such Wall"),
            std::string::npos)
      << renders.findJob(nowhere).result.message;
  renders.changed().disconnect(connection);
}

// Without a GPU the scenes still step -- a graph, a sensor, the network --
// and nothing draws.
TEST_F(PhRuntimeTest, WithoutAGpuTheShowStillRuns) {
  int code = -1;
  const std::string seen =
      runShow({}, {{"SDL_GPU_DRIVER", "no-such-gpu"}}, code);
  EXPECT_NE(seen.find("PhantomRuntime: running"), std::string::npos) << seen;
  EXPECT_NE(seen.find("no GPU"), std::string::npos) << seen;
  EXPECT_EQ(code, 0) << seen;
}

TEST_F(PhRuntimeTest, AShowThatRequiresAGpuDoesNotStartWithoutOne) {
  int code = -1;
  const std::string seen =
      runShow({"--gpu", "required"}, {{"SDL_GPU_DRIVER", "no-such-gpu"}}, code);
  EXPECT_EQ(seen.find("PhantomRuntime: running"), std::string::npos) << seen;
  EXPECT_EQ(code, 1) << seen;
}

TEST_F(PhRuntimeTest, TheGpuAndTheDisplayCanBeLeftOut) {
  int code = -1;
  const std::string seen = runShow({"--headless", "--gpu", "off"}, {}, code);
  EXPECT_NE(seen.find("PhantomRuntime: running"), std::string::npos) << seen;
  EXPECT_NE(seen.find("PhGpuServer: off"), std::string::npos) << seen;
  EXPECT_EQ(code, 0) << seen;
}

TEST_F(PhRuntimeTest, NoProjectAndNoArgumentsAreRefused) {
  PhProcess missing;
  ASSERT_TRUE(start(missing, {PhFilePath::toUtf8(root / "nowhere")}));
  EXPECT_EQ(exitCode(missing), 1);
  PhProcess bare;
  ASSERT_TRUE(bare.start(executable("PhantomRuntime"), {}));
  EXPECT_EQ(exitCode(bare), 64);
}

// The editor's executable hands --run to the runtime before anything of Qt
// starts: no display is needed to be told the project is not there.
TEST_F(PhRuntimeTest, TheStudioHandsRunToTheRuntime) {
  if (!fs::exists(PhFilePath::fromUtf8(executable("PhantomStudio"))))
    GTEST_SKIP() << "no PhantomStudio beside the tests";
  PhProcess process;
  ASSERT_TRUE(start(process, {"--run", PhFilePath::toUtf8(root / "nowhere")},
                    "PhantomStudio"));
  std::string seen;
  waitForLine(process, "no project", 30s, seen);
  EXPECT_EQ(exitCode(process), 1) << seen;
}

// Managed from outside when this machine says so: the endpoint is up, the
// show's scenes can be looked at, and it cannot be edited (the runtime's
// default).
TEST_F(PhRuntimeTest, ItsEndpointLooksButDoesNotEdit) {
  makeProject(true);
  std::random_device random;
  const int port = 20000 + static_cast<int>(random() % 20000);
  fs::create_directories(root / "user");
  {
    PhFile file(PhFilePath::toUtf8(root / "user" / "settings.toml"));
    ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Text));
    file.write("[McpSettings]\ninRuntime = true\nport = " +
               std::to_string(port) + "\n");
  }
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project")}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  ASSERT_NE(seen.find("MCP server: http"), std::string::npos) << seen;

  using Json = PhArchive;
  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  const auto call = [&](int id, const std::string &tool, Json arguments) {
    const Json message = Json::object(
        {{"jsonrpc", "2.0"},
         {"id", id},
         {"method", "tools/call"},
         {"params", Json::object({{"name", tool},
                                  {"arguments", std::move(arguments)}})}});
    const auto reply =
        client.post("/mcp", message.toJson(), "application/json");
    EXPECT_EQ(reply.status, 200) << reply.body;
    return reply.status == 200 ? Json::fromJson(reply.body) : Json();
  };
  const Json infos = call(
      1, "object_call",
      Json::object({{"subsystem", "SceneServer"}, {"method", "sceneInfos"}}));
  EXPECT_NE(infos.toJson().find("Show"), std::string::npos) << infos.toJson();
  const Json edit =
      call(2, "command_execute", Json::object({{"type", "CreateNodeCommand"}}));
  EXPECT_NE(edit.toJson().find("not allowed"), std::string::npos)
      << edit.toJson();

  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}

// An export is a folder that runs on its own: the runtime, the plugins the
// project uses and nothing else, and the project with what it only pointed at
// brought in. Started without arguments it plays the project beside it.
TEST_F(PhRuntimeTest, AnExportRunsOnItsOwnWithWhatTheProjectUses) {
  makeProject(true);
  auto &engine = PhEngine::instance();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  auto *scenes = engine.findSubsystem<PhSceneServer>();

  // A picture that lives outside the project, only pointed at.
  fs::create_directories(root / "outside");
  const fs::path picture = root / "outside" / "picture.png";
  ASSERT_TRUE(PhWriteImage(
      PhFilePath::toUtf8(picture),
      *PhImage::createSolid(4, 4, PhColor(1.0f, 0.0f, 0.0f, 1.0f))));
  ASSERT_TRUE(assets
                  ->importAsset(PhFilePath::toUtf8(picture),
                                PhFilePath::toUtf8(root / "project" / "assets"),
                                PhAssetMode::Reference)
                  .succeeded);

  // A 2D scene with a physics world that names no backend: it runs on the
  // default one, which is whatever plugin brings 2D physics.
  const std::string world =
      PhFilePath::toUtf8(root / "project" / "assets" / "World.asset");
  ASSERT_TRUE(assets->createAsset("Scene2d", world));
  scenes->findRuntimeForSceneId(scenes->openSceneAsset(world))
      ->runTaskSync([](PhScene &scene) {
        static_cast<PhScene2d &>(scene).createNodeWithComponent(
            "PhysicsWorldComponent2d", "World");
      });
  ASSERT_TRUE(scenes->saveSceneAsset(world));
  scenes->unregisterScene(world);
  const std::string physics2d = PhProvided::defaultOf("physics2d");
  const std::string physicsPlugin =
      physics2d.empty() ? std::string()
                        : PhProvided::ownerOf("physics2d", physics2d);

  const fs::path out = root / "export";
  {
    PhProcess process;
    ASSERT_TRUE(
        start(process, {PhFilePath::toUtf8(root / "project"), "--export",
                        PhFilePath::toUtf8(out), "--as", "folder"}));
    std::string seen;
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
  }

  // Only the runtime's own files: no editor beside it.
  const fs::path runtime =
      out / PhFilePath::fromUtf8(executable("PhantomRuntime")).filename();
  EXPECT_TRUE(fs::exists(runtime));
  EXPECT_FALSE(fs::exists(out / "PhantomStudio"));
  EXPECT_TRUE(fs::exists(out / "shader"));
  EXPECT_TRUE(fs::exists(out / "LICENSE"));

  // The plugins shipped are the report's, each with its reasons.
  const auto report = PhArchiveFile::read(
      PhFilePath::toUtf8(out / "export.toml"), PhArchive::Format::TOML);
  ASSERT_TRUE(report);
  std::vector<std::string> shipped;
  for (const PhArchive &plugin : (*report)["plugins"].elements()) {
    shipped.push_back(plugin.value("id", ""));
    EXPECT_GT(plugin["reasons"].size(), 0u);
  }
  size_t bundles = 0;
  if (fs::exists(out / "plugins"))
    for ([[maybe_unused]] const auto &entry :
         fs::directory_iterator(out / "plugins"))
      ++bundles;
  EXPECT_EQ(bundles, shipped.size());
  if (!physicsPlugin.empty())
    EXPECT_NE(std::ranges::find(shipped, physicsPlugin), shipped.end())
        << physicsPlugin << " brings the 2D physics the world runs on";

  // The picture came in, and its asset says it is the project's now.
  EXPECT_TRUE(fs::exists(out / "project" / "assets" / "picture.png"));
  const auto asset = PhArchiveFile::read(
      PhFilePath::toUtf8(out / "project" / "assets" / "picture.asset"),
      PhArchive::Format::TOML);
  ASSERT_TRUE(asset);
  EXPECT_EQ(asset->value("mode", ""), "Copy");
  EXPECT_EQ(asset->value("source", ""), "assets://picture.png");

  // Moved away from where it was made, it still runs: nothing in it points
  // back at the project or at this build.
  fs::rename(root / "project", root / "project-gone");
  fs::rename(root / "outside", root / "outside-gone");
  {
    PhProcess process;
    ASSERT_TRUE(process.start(
        PhFilePath::toUtf8(runtime),
        {"--user-dir", PhFilePath::toUtf8(root / "user")},
        {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
    std::string seen;
    ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
        << seen;
    EXPECT_TRUE(process.interrupt());
    EXPECT_EQ(exitCode(process), 0) << seen;
  }
}

// As an application it is a program of its own: named, with settings of its
// own that begin as this machine's outputs are, and for its project alone.
TEST_F(PhRuntimeTest, AnExportedApplicationIsAProgramOfItsOwn) {
  makeProject(true);
  auto &server = PhEngine::instance().getSubsystem<PhSettingsServer>();
  auto *settings = PhSettingsServer::section<PhExportSettings>();
  ASSERT_NE(settings, nullptr);
  settings->name = "動き Show";
  settings->company = "Company";
  settings->icon = "assets://icon.png";
  settings->version = "1.5";
#ifndef _WIN32 // where it needs NSIS
  settings->installer = true;
#endif
  ASSERT_TRUE(PhWriteImage(
      PhFilePath::toUtf8(root / "project" / "assets" / "icon.png"),
      *PhImage::createSolid(256, 256, PhColor(1.0f, 0.0f, 0.0f, 1.0f))));
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  launch->scenes.push_back("assets://Gone.asset");
  server.saveScope(PhSettingsScope::Project);
  launch->scenes.pop_back();
  *settings = {};
  // This machine's: which card an output is on, and an endpoint it serves.
  const auto writeUser = [&](const std::string &text) {
    fs::create_directories(root / "user");
    std::ofstream(root / "user" / "settings.toml") << text;
  };
  writeUser("[OutputBindings]\noutputEnabled = false\n"
            "[[OutputBindings.bindings]]\n__type = \"OutputBinding\"\n"
            "target = \"card\"\ndeviceId = \"second\"\n");

  const fs::path out = root / "export";
  {
    PhProcess process;
    ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"),
                                "--export", PhFilePath::toUtf8(out)}));
    std::string seen;
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
    EXPECT_NE(seen.find("shows no window"), std::string::npos) << seen;
    EXPECT_NE(seen.find("assets://Gone.asset is to open"), std::string::npos)
        << seen;
    EXPECT_EQ(seen.find("assets://Show.asset is to open"), std::string::npos)
        << seen;
  }
  const fs::path program = programOf(out, "動き Show");
  const fs::path files = filesOf(out, "動き Show");
  EXPECT_TRUE(fs::exists(program));
  EXPECT_FALSE(fs::exists(
      program.parent_path() /
      PhFilePath::fromUtf8(executable("PhantomRuntime")).filename()));
  // Its project is in one file, which says nothing to who looks into it.
  EXPECT_TRUE(fs::exists(files / "project.phpack"));
  EXPECT_FALSE(fs::exists(files / "project" / "phantom.toml"));
  EXPECT_FALSE(fs::exists(files / "project" / "assets" / "Show.asset"));
#if defined(__APPLE__)
  EXPECT_TRUE(fs::exists(root / PhFilePath::fromUtf8("動き Show-1.5.dmg")));
  EXPECT_FALSE(fs::is_symlink(out / "Applications"));
  EXPECT_TRUE(fs::exists(files / "Icon.icns"));
#elif !defined(_WIN32)
  EXPECT_TRUE(fs::exists(root / PhFilePath::fromUtf8("動き Show-1.5.tar.gz")));
  EXPECT_TRUE(fs::exists(out / "install.sh"));
#endif
  // Where it was made is nobody's business.
  EXPECT_FALSE(fs::exists(out / "export.toml"));
  const auto defaults =
      PhArchiveFile::read(PhFilePath::toUtf8(files / "phantom-defaults.toml"),
                          PhArchive::Format::TOML);
  ASSERT_TRUE(defaults);
  const PhArchive *bindings = defaults->find("OutputBindings");
  ASSERT_NE(bindings, nullptr);
  EXPECT_NE(bindings->toJson().find("second"), std::string::npos);
  // Not that this machine keeps its outputs dark.
  EXPECT_FALSE(bindings->has("outputEnabled"));

  fs::rename(root / "project", root / "project-gone");
  const auto run = [&](std::vector<std::string> args, PhProcess &process) {
    args.insert(args.end(), {"--no-dialogs", "--user-dir",
                             PhFilePath::toUtf8(root / "user")});
    return process.start(
        PhFilePath::toUtf8(program), args,
        {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}});
  };
  // Its project and no other, and nothing is made of it again.
  for (const std::vector<std::string> &refused :
       {std::vector<std::string>{PhFilePath::toUtf8(root / "project-gone")},
        {"--export", PhFilePath::toUtf8(root / "again")}}) {
    PhProcess process;
    ASSERT_TRUE(run(refused, process));
    EXPECT_EQ(exitCode(process), 64);
  }
  EXPECT_FALSE(fs::exists(root / "again"));

  // Not to be managed from outside, whatever this machine says, unless it was
  // made to be.
  writeUser("[McpSettings]\ninRuntime = true\nport = " +
            std::to_string(20000 + std::random_device{}() % 20000) + "\n");
  {
    PhProcess process;
    ASSERT_TRUE(run({PhFilePath::toUtf8(files / "project")}, process));
    std::string seen;
    ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
        << seen;
    EXPECT_EQ(seen.find("MCP server: http"), std::string::npos) << seen;
    EXPECT_TRUE(process.interrupt());
    EXPECT_EQ(exitCode(process), 0) << seen;
  }

  // Nobody reads the project but the application, which has the key.
  EXPECT_TRUE(PhFilePack::isEncrypted(files / "project.phpack"));
  EXPECT_FALSE(fs::exists(PhFilePath::fromUtf8(
      PhFilePath::toUtf8(out.parent_path() / program.stem()) + ".phkey")));

  // One that did not arrive whole says so.
  fs::resize_file(files / "project.phpack",
                  fs::file_size(files / "project.phpack") / 2);
  {
    PhProcess process;
    ASSERT_TRUE(run({}, process));
    std::string seen;
    EXPECT_TRUE(waitForLine(process, "project.phpack is damaged", 60s, seen))
        << seen;
    EXPECT_EQ(exitCode(process), 1);
  }

  // Again into the same folder: it is an earlier export.
  fs::rename(root / "project-gone", root / "project");
  PhProcess again;
  ASSERT_TRUE(start(again, {PhFilePath::toUtf8(root / "project"), "--export",
                            PhFilePath::toUtf8(out)}));
  std::string seen;
  waitForLine(again, "Exported to", 300s, seen);
  EXPECT_EQ(exitCode(again), 0) << seen;
}

// A 3D scene with a camera, saved as scenes are, is all it takes: the
// application plays it and has a window for it, with no output set up. That the
// window is asked for, not what is in it: SDL's offscreen driver has none that
// a GPU can draw to.
TEST_F(PhRuntimeTest, AnExportedApplicationShowsWhatItsCameraSees) {
  makeProject(false);
  auto &engine = PhEngine::instance();
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const std::string room =
      PhFilePath::toUtf8(root / "project" / "assets" / "Room.asset");
  ASSERT_TRUE(assets.createAsset("Scene3d", room));
  ASSERT_TRUE(scenes.findRuntimeForSceneId(scenes.openSceneAsset(room))
                  ->runTaskSync([](PhScene &scene) {
                    dynamic_cast<PhScene3d &>(scene)
                        .rootNode()
                        ->addChild(std::make_unique<PhNode3d>("Eye"))
                        ->addComponent(std::make_shared<PhCameraComponent3d>());
                  }));
  ASSERT_TRUE(scenes.saveSceneAsset(room));
  scenes.unregisterScene(room);
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  launch->scenes = {"assets://Room.asset"};
  auto *settings = PhSettingsServer::section<PhExportSettings>();
  settings->name = "Room";
  settings->remoteManagement = true; // to ask it how it is
  engine.getSubsystem<PhSettingsServer>().saveScope(PhSettingsScope::Project);
  *settings = {};
  launch->scenes.clear();

  const fs::path out = root / "export";
  {
    PhProcess process;
    ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"),
                                "--export", PhFilePath::toUtf8(out)}));
    std::string seen;
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
    EXPECT_EQ(seen.find("window"), std::string::npos) << seen;
  }
  const int port = 20000 + static_cast<int>(std::random_device{}() % 20000);
  fs::create_directories(root / "user");
  std::ofstream(root / "user" / "settings.toml")
      << "[McpSettings]\ninRuntime = true\nport = " << port << "\n";
  PhProcess process;
  ASSERT_TRUE(process.start(
      PhFilePath::toUtf8(programOf(out, "Room")),
      {"--no-dialogs", "--user-dir", PhFilePath::toUtf8(root / "user")},
      {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
  std::string seen;
  EXPECT_TRUE(waitForLine(process, "a window shows 'Room / Eye'", 120s, seen))
      << seen;
  PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
  const auto reply = client.post(
      "/mcp",
      R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":)"
      R"("object_call","arguments":{"subsystem":"SceneServer","method":)"
      R"("sceneInfos"}}})",
      "application/json");
  EXPECT_NE(reply.body.find("Running"), std::string::npos) << reply.body;
  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}

// Its scenes come one after the other, and none has an output: one window shows
// whichever is on.
TEST_F(PhRuntimeTest, AnExportedApplicationPlaysItsSceneFlow) {
  makeProject(false);
  auto &engine = PhEngine::instance();
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const auto pathOf = [&](const char *name) {
    return PhFilePath::toUtf8(root / "project" / "assets" /
                              (std::string(name) + ".asset"));
  };
  for (const char *name : {"Attract", "Game"}) {
    ASSERT_TRUE(assets.createAsset("Scene3d", pathOf(name)));
    ASSERT_TRUE(
        scenes.findRuntimeForSceneId(scenes.openSceneAsset(pathOf(name)))
            ->runTaskSync([](PhScene &scene) {
              dynamic_cast<PhScene3d &>(scene)
                  .rootNode()
                  ->addChild(std::make_unique<PhNode3d>("Eye"))
                  ->addComponent(std::make_shared<PhCameraComponent3d>());
            }));
    ASSERT_TRUE(scenes.saveSceneAsset(pathOf(name)));
    scenes.unregisterScene(pathOf(name));
  }
  ASSERT_TRUE(assets.createAsset("SceneFlow", pathOf("Flow")));
  ASSERT_TRUE(
      scenes.findRuntimeForSceneId(scenes.openSceneAsset(pathOf("Flow")))
          ->runTaskSync([&](PhScene &scene) {
            PhGraph &graph = dynamic_cast<PhSceneFlow &>(scene).graph();
            PhSceneStateNode *first = nullptr;
            for (PhGraphNode *node : graph.nodes())
              if (auto *state = dynamic_cast<PhSceneStateNode *>(node))
                first = state;
            first->setScenes({assets.assetByPath(pathOf("Attract")).id});
            auto *second = dynamic_cast<PhSceneStateNode *>(
                graph.createNode("SceneStateNode"));
            second->setScenes({assets.assetByPath(pathOf("Game")).id});
            auto *way = dynamic_cast<PhSceneTransitionNode *>(
                graph.createNode("SceneTransitionNode"));
            way->setWhen(PhSceneTransitionWhen::After);
            way->setSeconds(1.0);
            way->setTransition(PhTransition::Crossfade);
            way->setDuration(0.5);
            EXPECT_TRUE(graph.connectByPortNames(first, "onward", way, "from"));
            EXPECT_TRUE(graph.connectByPortNames(way, "to", second, "enter"));
          }));
  ASSERT_TRUE(scenes.saveSceneAsset(pathOf("Flow")));
  scenes.unregisterScene(pathOf("Flow"));
  auto *launch = PhSettingsServer::section<PhLaunchSettings>();
  launch->scenes = {"assets://Flow.asset"};
  auto *settings = PhSettingsServer::section<PhExportSettings>();
  settings->name = "Flow";
  engine.getSubsystem<PhSettingsServer>().saveScope(PhSettingsScope::Project);
  *settings = {};
  launch->scenes.clear();

  const fs::path out = root / "export";
  {
    PhProcess process;
    ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"),
                                "--export", PhFilePath::toUtf8(out)}));
    std::string seen;
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
  }
  PhProcess process;
  ASSERT_TRUE(process.start(
      PhFilePath::toUtf8(programOf(out, "Flow")),
      {"--no-dialogs", "--user-dir", PhFilePath::toUtf8(root / "user")},
      {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
  std::string seen;
  EXPECT_TRUE(
      waitForLine(process, "a window shows 'Attract / Eye'", 120s, seen))
      << seen;
  EXPECT_TRUE(waitForLine(process, "a window shows 'Game / Eye'", 60s, seen))
      << seen;
  std::this_thread::sleep_for(500ms);
  EXPECT_TRUE(process.isRunning()) << "the window went over, and did not close";
  EXPECT_EQ(seen.find("did not come in time"), std::string::npos) << seen;
  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}

TEST_F(PhRuntimeTest, AnExportedApplicationMayNeedItsKeyFromOutside) {
  makeProject(true);
  auto *settings = PhSettingsServer::section<PhExportSettings>();
  ASSERT_NE(settings, nullptr);
  settings->name = "Guarded";
  settings->encryption = PhExportEncryption::KeyInFile;
  PhEngine::instance().getSubsystem<PhSettingsServer>().saveScope(
      PhSettingsScope::Project);
  *settings = {};

  const fs::path out = root / "export";
  const fs::path keyFile = root / "Guarded.phkey";
  const auto exported = [&] {
    PhProcess process;
    // With a slash, as a shell completes it: the key is beside it all the same.
    ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"),
                                "--export", PhFilePath::toUtf8(out) + "/"}));
    std::string seen;
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
    EXPECT_NE(seen.find("Guarded.phkey"), std::string::npos) << seen;
  };
  exported();
  std::string problem;
  const auto key = PhExportedApp::readKey(keyFile, problem);
  ASSERT_TRUE(key) << problem;
  // The key does not go along by itself.
  EXPECT_FALSE(fs::exists(out / "Guarded.phkey"));
  EXPECT_FALSE(fs::exists(filesOf(out, "Guarded") / "Guarded.phkey"));

  const auto runs = [&](std::vector<std::string> args, std::string &seen) {
    args.insert(args.end(), {"--no-dialogs", "--user-dir",
                             PhFilePath::toUtf8(root / "user")});
    PhProcess process;
    EXPECT_TRUE(process.start(
        PhFilePath::toUtf8(programOf(out, "Guarded")), args,
        {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
    if (!waitForLine(process, "PhantomRuntime: running", 120s, seen)) {
      EXPECT_EQ(exitCode(process), 1) << seen;
      return false;
    }
    EXPECT_TRUE(process.interrupt());
    EXPECT_EQ(exitCode(process), 0) << seen;
    return true;
  };
  std::string seen;
  EXPECT_FALSE(runs({}, seen));
  EXPECT_NE(seen.find("Its key is missing"), std::string::npos) << seen;
  seen.clear();
  EXPECT_FALSE(
      runs({"--secret", "project-key=" + PhPackKey::make()->toText()}, seen));
  EXPECT_NE(seen.find("does not open with this key"), std::string::npos)
      << seen;
  seen.clear();
  EXPECT_TRUE(runs({"--secret", "project-key=" + key->toText()}, seen)) << seen;

  // A machine that has the key goes on when a new version takes the place of
  // the one it had.
  fs::create_directories(root / "user");
  fs::copy_file(keyFile, root / "user" / "Guarded.phkey");
  exported();
  EXPECT_EQ(PhExportedApp::readKey(keyFile, problem), key);
  seen.clear();
  EXPECT_TRUE(runs({}, seen)) << seen;
}

// What nobody may be able to take out goes only into an application that keeps
// it, and what is left of one that failed does not have it.
TEST_F(PhRuntimeTest, AnExportKeepsWhatIsProtected) {
  makeProject(true);
  const fs::path assets = root / "project" / "assets";
  ASSERT_TRUE(
      PhWriteImage(PhFilePath::toUtf8(assets / "wall.png"),
                   *PhImage::createSolid(8, 8, PhColor(1.0f, 0.0f, 0.0f))));
  std::ofstream(assets / "wall.asset")
      << "id = \"wall\"\nmode = \"Copy\"\noriginalName = \"wall.png\"\n"
         "source = \"assets://wall.png\"\ntype = \"ImageTextureResource\"\n"
         "[origin]\nprovider = \"Site\"\nlicense = \"Royalty Free\"\n"
         "isProtected = true\n";
  auto &server = PhEngine::instance().getSubsystem<PhSettingsServer>();
  auto *settings = PhSettingsServer::section<PhExportSettings>();
  ASSERT_NE(settings, nullptr);
  const fs::path out = root / "export";
  const auto exported = [&](const PhExportSettings &chosen, std::string &seen) {
    settings->form = chosen.form;
    settings->packs = chosen.packs;
    settings->encryption = chosen.encryption;
    settings->remoteManagement = chosen.remoteManagement;
    server.saveScope(PhSettingsScope::Project);
    settings->form = PhExportForm::Application;
    settings->packs = true;
    settings->encryption = PhExportEncryption::KeyInProgram;
    settings->remoteManagement = false;
    fs::remove_all(out);
    seen.clear();
    PhProcess process;
    EXPECT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"),
                                "--export", PhFilePath::toUtf8(out)}));
    waitForLine(process, "Exported to", 300s, seen);
    const int code = exitCode(process);
    for (std::string line; process.readLineFor(line, 100ms);)
      seen += line + "\n";
    return code;
  };
  const auto isLoose = [&] {
    for (const auto &entry : fs::recursive_directory_iterator(out))
      if (entry.path().filename() == "wall.png")
        return true;
    return false;
  };

  std::string seen;
  PhExportSettings chosen;
  chosen.encryption = PhExportEncryption::None;
  chosen.remoteManagement = true;
  EXPECT_EQ(exported(chosen, seen), 1) << seen;
  EXPECT_NE(seen.find("wall.asset (Royalty Free): nobody may"),
            std::string::npos)
      << seen;
  EXPECT_NE(seen.find("encrypt it"), std::string::npos) << seen;
  EXPECT_NE(seen.find("remote management"), std::string::npos) << seen;
  EXPECT_FALSE(fs::exists(out));

  EXPECT_EQ(exported({}, seen), 0) << seen;
  EXPECT_FALSE(isLoose());

  chosen = {};
  chosen.form = PhExportForm::Folder;
  EXPECT_EQ(exported(chosen, seen), 0) << seen;
  EXPECT_NE(seen.find("keep the folder to yourself"), std::string::npos)
      << seen;
  EXPECT_TRUE(isLoose());

  // What is not for commercial use is exported, and named once however many
  // files it has.
  for (const char *name : {"seat", "legs"})
    std::ofstream(assets / (std::string(name) + ".asset"))
        << "id = \"" << name
        << "\"\nmode = \"Copy\"\noriginalName = \"wall.png\"\n"
           "source = \"assets://wall.png\"\ntype = \"ImageTextureResource\"\n"
           "[origin]\nprovider = \"Site\"\nname = \"Old Chair\"\n"
           "license = \"CC-BY-NC-4.0\"\nisNonCommercial = true\n";
  EXPECT_EQ(exported({}, seen), 0) << seen;
  EXPECT_NE(
      seen.find("Not for commercial use: Old Chair (CC-BY-NC-4.0). Do not"),
      std::string::npos)
      << seen;

  // Seen only when it is packed: a script opens it.
  std::ofstream(assets / "open.py") << "open('wall.png')\n";
  EXPECT_EQ(exported({}, seen), 1) << seen;
  EXPECT_NE(seen.find("wall.png is under a licence"), std::string::npos)
      << seen;
  EXPECT_FALSE(isLoose());
}

// The compiler of shader graphs stays behind: what goes is what it made, and
// with that the graph draws.
TEST_F(PhRuntimeTest, AnExportCarriesShadersAndNotTheirCompiler) {
  auto &engine = PhEngine::instance();
  auto &plugins = engine.getSubsystem<PhPluginServer>();
  if (!plugins.manifestOf("ShaderGraph"))
    GTEST_SKIP() << "no ShaderGraph plugin beside the tests";
  makeProject(true);
  PhSettingsServer::section<PhPluginSettings>()->enabled.push_back(
      "ShaderGraph");
  engine.getSubsystem<PhSettingsServer>().saveScope(PhSettingsScope::Project);
  plugins.applySettings();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  const fs::path folder = root / "project" / "assets";
  ASSERT_TRUE(assets->createAsset("ShaderGraphResource",
                                  PhFilePath::toUtf8(folder / "Paint.asset")));
  const auto graph = std::dynamic_pointer_cast<PhShaderGraphResource>(
      assets->openAsset(PhFilePath::toUtf8(folder / "Paint.asset")));
  ASSERT_TRUE(graph);
  // As it comes from another machine: nothing compiled.
  graph->load();
  ASSERT_TRUE(graph->waitBuilt(60s));
  ASSERT_TRUE(graph->program()) << graph->status().message;
  fs::remove_all(root / "project" / ".phantom" / "shaders");

  const auto exported = [&](const fs::path &out, std::string &seen) {
    PhProcess process;
    EXPECT_TRUE(
        start(process, {PhFilePath::toUtf8(root / "project"), "--export",
                        PhFilePath::toUtf8(out), "--as", "folder"}));
    waitForLine(process, "Exported to", 300s, seen);
    return exitCode(process);
  };
  const fs::path out = root / "export";
  std::string seen;
  ASSERT_EQ(exported(out, seen), 0) << seen;
  EXPECT_FALSE(fs::exists(out / "plugins" / "ShaderGraph"));
  size_t shaders = 0;
  for (const auto &entry : fs::recursive_directory_iterator(
           out / "project" / ".phantom" / "shaders"))
    shaders +=
        entry.is_regular_file() && entry.path().filename() != "shader.json";
  EXPECT_EQ(shaders, 1u);

  // The project still lists the plugin; that it is not there stops nothing.
  {
    PhProcess process;
    ASSERT_TRUE(process.start(
        PhFilePath::toUtf8(
            out /
            PhFilePath::fromUtf8(executable("PhantomRuntime")).filename()),
        {"--user-dir", PhFilePath::toUtf8(root / "user")},
        {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
    std::string log;
    ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, log))
        << log;
    EXPECT_TRUE(process.interrupt());
    EXPECT_EQ(exitCode(process), 0) << log;
  }

  // One that does not compile stops the export rather than the show.
  auto broken = graph->model();
  broken["nodes"] = PhArchive::array();
  broken["connections"] = PhArchive::array();
  graph->setModel(broken);
  ASSERT_TRUE(
      graph->saveSource(PhFilePath::toUtf8(folder / "Paint.shadergraph")));
  EXPECT_EQ(exported(root / "broken", seen), 1) << seen;
  EXPECT_NE(seen.find("Paint"), std::string::npos) << seen;
}

// A shape made of nodes is worked out where it is shown, by the engine alone:
// each frame of a movie has that of its own moment.
TEST_F(PhRuntimeTest, AnExportMakesItsGeometryGraphs) {
  makeProject(false);
  auto &engine = PhEngine::instance();
  if (!engine.getSubsystem<PhGpuServer>().device())
    GTEST_SKIP() << "no GPU";
  auto &assets = engine.getSubsystem<PhAssetServer>();
  auto &scenes = engine.getSubsystem<PhSceneServer>();
  const fs::path folder = root / "project" / "assets";

  const std::string shape = PhFilePath::toUtf8(folder / "Lift.asset");
  ASSERT_TRUE(assets.createAsset("GeometryGraphResource", shape));
  const auto graph = std::dynamic_pointer_cast<PhGeometryGraphResource>(
      assets.openAsset(shape));
  ASSERT_TRUE(graph);
  // A box that is above the middle of the picture half a second later.
  PhGraph nodes;
  nodes.setFamily(PhGeometryGraphResource::kFamily);
  auto *box = nodes.createNode("GeometryShapeNode");
  auto *lift = nodes.createNode("GeometrySetValueNode");
  auto *end = nodes.createNode("GeometryOutputNode");
  ASSERT_TRUE(box && lift && end);
  ASSERT_TRUE(lift->setProperty("column", std::string("position")));
  ASSERT_TRUE(lift->setProperty(
      "value", std::string("position + vec3(0, time * 2, 0)")));
  ASSERT_TRUE(nodes.connectByPortNames(box, "geometry", lift, "geometry"));
  ASSERT_TRUE(nodes.connectByPortNames(lift, "geometry", end, "geometry"));
  ASSERT_TRUE(graph->setModel(PhGraphArchive::saveGraph(nodes)));
  ASSERT_TRUE(graph->saveSource());

  const std::string room = PhFilePath::toUtf8(folder / "Room.asset");
  ASSERT_TRUE(assets.createAsset("Scene3d", room));
  auto runtime = scenes.findRuntimeForSceneId(scenes.openSceneAsset(room));
  ASSERT_NE(runtime, nullptr);
  ASSERT_TRUE(runtime->runTaskSync([&](PhScene &scene) {
    auto &space = dynamic_cast<PhScene3d &>(scene);
    space.setClearColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
    auto *eye = space.rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    eye->transform().setPosition({0.0f, 0.0f, 4.0f});
    eye->transform().lookAt({0.0f, 0.0f, 0.0f});
    eye->addComponent(std::make_shared<PhCameraComponent3d>());
    auto *lamp = space.rootNode()->addChild(std::make_unique<PhNode3d>("Lamp"));
    lamp->transform().setPosition({1.0f, 2.0f, 4.0f});
    lamp->transform().lookAt({0.0f, 0.0f, 0.0f});
    lamp->addComponent(std::make_shared<PhLightComponent3d>());
    auto *node = space.rootNode()->addChild(std::make_unique<PhNode3d>("Lift"));
    EXPECT_TRUE(node->createComponentWithProperties(
        "GeometryGraphComponent3d",
        {{"graph", PhVariant(std::shared_ptr<PhResource>(graph))}}));
    // As New in the editor does: with a material on it.
    for (PhComponent *component : node->nodeComponents())
      component->onMadeNew();
  }));
  ASSERT_TRUE(scenes.saveSceneAsset(room));
  runtime.reset();
  scenes.unregisterScene(room);
  PhSettingsServer::section<PhLaunchSettings>()->scenes = {
      "assets://Room.asset"};
  engine.getSubsystem<PhSettingsServer>().saveScope(PhSettingsScope::Project);

  const fs::path out = root / "export";
  std::string seen;
  {
    PhProcess process;
    ASSERT_TRUE(
        start(process, {PhFilePath::toUtf8(root / "project"), "--export",
                        PhFilePath::toUtf8(out), "--as", "folder"}));
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
  }
  EXPECT_FALSE(fs::exists(out / "plugins" / "ShaderGraph"));

  const fs::path movie = root / "out" / "lift.png";
  {
    PhProcess process;
    ASSERT_TRUE(process.start(
        PhFilePath::toUtf8(
            out /
            PhFilePath::fromUtf8(executable("PhantomRuntime")).filename()),
        {"--user-dir", PhFilePath::toUtf8(root / "user"), "--render",
         PhFilePath::toUtf8(movie), "--duration", "0.6", "--fps", "10",
         "--size", "64x64"},
        {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
    seen.clear();
    waitForLine(process, "Rendered", 120s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
  }
  const auto redIn = [&](const char *name) {
    PhImage image;
    EXPECT_TRUE(PhReadImage(PhFilePath::toUtf8(root / "out" / name), image))
        << name;
    if (!image.isValid())
      return -1;
    const int channels = static_cast<int>(image.totalBytes()) / (64 * 64);
    return static_cast<int>(image.data()[(32 * 64 + 32) * channels]);
  };
  EXPECT_GT(redIn("lift.0000.png"), 20) << "there from the first frame on";
  EXPECT_LT(redIn("lift.0005.png"), 20) << "and gone up";
}

// An export writes only into a folder that is empty, absent, or an earlier
// export: it never clears someone's files.
TEST_F(PhRuntimeTest, AnExportDoesNotWriteOverAFolderOfSomethingElse) {
  makeProject(true);
  const fs::path out = root / "taken";
  fs::create_directories(out);
  {
    std::ofstream(out / "keep.txt") << "mine";
  }
  PhProcess process;
  ASSERT_TRUE(start(process, {PhFilePath::toUtf8(root / "project"), "--export",
                              PhFilePath::toUtf8(out)}));
  std::string seen;
  waitForLine(process, "not an earlier export", 300s, seen);
  EXPECT_EQ(exitCode(process), 1) << seen;
  EXPECT_TRUE(fs::exists(out / "keep.txt"));
}

// A workflow exported with its webhook serves on its own: each call a run,
// all at once, each caller answered by its own.
TEST_F(PhRuntimeTest, AnExportedWorkflowAnswersCallsAtOnce) {
  makeProject(true);
  auto &engine = PhEngine::instance();
  auto *assets = engine.findSubsystem<PhAssetServer>();
  auto *scenes = engine.findSubsystem<PhSceneServer>();

  uint16_t port = 0;
  {
    PhTcpListener listener;
    listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    port = listener.localEndpoint().port();
  }
  const std::string hookPath =
      PhFilePath::toUtf8(root / "project" / "assets" / "Orders.asset");
  ASSERT_TRUE(assets->createAsset("WebhookReceiverResource", hookPath));
  auto hook = std::dynamic_pointer_cast<PhWebhookReceiverResource>(
      assets->openAsset(hookPath));
  ASSERT_NE(hook, nullptr);
  hook->setAddress("127.0.0.1");
  hook->setPort(port);
  hook->setPath("/orders");
  hook->setScheme(PhWebhookScheme::None);
  hook->setReply(PhWebhookReply::FromGraph);
  ASSERT_TRUE(assets->saveInstanceAsset(hookPath));

  const std::string show =
      PhFilePath::toUtf8(root / "project" / "assets" / "Show.asset");
  auto runtime = scenes->findRuntimeForSceneId(scenes->openSceneAsset(show));
  ASSERT_NE(runtime, nullptr);
  runtime->runTaskSync([&](PhScene &scene) {
    auto &graphScene = static_cast<PhGraphScene &>(scene);
    graphScene.setExecution(PhGraphExecution::OneShot);
    auto &graph = graphScene.graph();
    auto *receive = static_cast<PhWebhookReceiveNode *>(
        graph.addNode(std::make_shared<PhWebhookReceiveNode>()));
    receive->setWebhook(hook);
    auto *wait = static_cast<PhDelayNode *>(
        graph.addNode(std::make_shared<PhDelayNode>()));
    wait->setDelaySeconds(0.5);
    auto *format = static_cast<PhFormatTextNode *>(
        graph.addNode(std::make_shared<PhFormatTextNode>()));
    format->setFormat("got {{body}}");
    graph.connectByPortNames(receive, "received", wait, "in");
    graph.connectByPortNames(wait, "out", receive, "reply");
    graph.connectByPortNames(receive, "body", format, "body");
    graph.connectByPortNames(format, "text", receive, "response");
  });
  runtime->start();
  ASSERT_TRUE(scenes->saveSceneAsset(show));
  scenes->unregisterScene(show);
  hook.reset();

  const fs::path out = root / "export";
  {
    PhProcess process;
    ASSERT_TRUE(
        start(process, {PhFilePath::toUtf8(root / "project"), "--export",
                        PhFilePath::toUtf8(out), "--as", "folder"}));
    std::string seen;
    waitForLine(process, "Exported to", 300s, seen);
    ASSERT_EQ(exitCode(process), 0) << seen;
  }
  fs::rename(root / "project", root / "project-gone");

  PhProcess process;
  ASSERT_TRUE(process.start(
      PhFilePath::toUtf8(
          out / PhFilePath::fromUtf8(executable("PhantomRuntime")).filename()),
      {"--user-dir", PhFilePath::toUtf8(root / "user")},
      {{"SDL_VIDEO_DRIVER", "offscreen"}, {"SDL_AUDIO_DRIVER", "dummy"}}));
  std::string seen;
  ASSERT_TRUE(waitForLine(process, "PhantomRuntime: running", 120s, seen))
      << seen;
  const auto post = [port](const std::string &body) {
    PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
    client.setReadTimeout(20);
    return client.post("/orders", body, "application/json");
  };
  const auto until = std::chrono::steady_clock::now() + 30s;
  while (post("{}").status == 0 && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(100ms);

  const auto began = std::chrono::steady_clock::now();
  std::vector<std::future<PhHttpClient::Response>> calls;
  for (int i = 0; i < 20; ++i)
    calls.push_back(std::async(std::launch::async, [&post, i] {
      return post(std::format(R"({{"n":{}}})", i));
    }));
  for (int i = 0; i < 20; ++i) {
    const auto answer = calls[i].get();
    EXPECT_EQ(answer.status, 200) << answer.body;
    EXPECT_EQ(answer.body, std::format(R"(got {{"n":{}}})", i));
  }
  // Twenty half-second runs one after another would be ten seconds.
  EXPECT_LT(std::chrono::steady_clock::now() - began, 5s);
  EXPECT_TRUE(process.interrupt());
  EXPECT_EQ(exitCode(process), 0) << seen;
}
