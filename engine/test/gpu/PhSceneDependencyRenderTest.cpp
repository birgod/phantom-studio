#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <os/PhThread.hpp>
#include <output/PhDisplayClock.hpp>
#include <output/PhOutputServer.hpp>
#include <output/PhOutputTarget.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/output/PhOutputResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <functional>
#include <iterator>
#include <limits>
#include <memory>
#include <thread>

#include <gtest/gtest.h>

// Scenes that draw with each other's pictures, and what the engine makes of
// it: the dependencies it infers from their references, whether the
// downstream scene waits for the upstream one, and what reaches an output.
//
// Two runtimes and an output, stepped by hand -- the order the steps run in is
// the subject, so no thread is left to choose it.
namespace {

constexpr const char *kStudioPath = "scenes/studio.scene";
constexpr const char *kShowPath = "scenes/show.scene";

// An output device that takes every frame and keeps nothing: what reaches it
// is what the statistics count.
class SinkTarget : public PhOutputTarget {
public:
  bool open() override { return true; }
  void close() override {}
  void present(PhOutputCompositor &,
               const std::vector<PhOutputFeed> &) override {}
};

class SinkOutputResource : public PhOutputResource {
public:
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &) override {
    return std::make_unique<SinkTarget>();
  }
  PhVector2i defaultResolution() const override { return {64, 64}; }
};

// The same, presented by the output worker the way a window is: what a live
// run measures.
class WorkerSinkTarget : public SinkTarget {
public:
  PhOutputTargetCaps caps() const override {
    PhOutputTargetCaps caps;
    caps.requiresMainThread = false;
    return caps;
  }
};

class WorkerSinkOutputResource : public PhOutputResource {
public:
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &) override {
    return std::make_unique<WorkerSinkTarget>();
  }
  PhVector2i defaultResolution() const override { return {64, 64}; }
};

class PhSceneDependencyRender : public ::testing::Test {
protected:
  static bool _engineReady;
  PhSceneServer *_scenes = nullptr;
  std::vector<std::shared_ptr<void>> _keepAlive;

  std::shared_ptr<PhScene3d> _studio;
  PhCameraComponent3d *_camera = nullptr;
  PhMeshRendererComponent3d *_screen = nullptr;

  std::shared_ptr<PhSceneComposite> _show;
  PhLayer *_canvasNode = nullptr;
  PhCanvasLayerComponent *_canvas = nullptr;
  PhCameraSourceLayerComponent *_layer = nullptr;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed";
    _scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);

    _studio = std::make_shared<PhScene3d>();
    _studio->setName("Studio");
    auto *cameraNode =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Stage Cam"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({32, 32}); // the layer's: one picture, unscaled
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    _camera = camera.get();
    cameraNode->addComponent(std::move(camera));
    auto *screenNode =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Screen"));
    auto plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(4.0f, 4.0f));
    _keepAlive.push_back(plane);
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(plane));
    screenNode->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    _screen = renderer.get();
    screenNode->addComponent(std::move(renderer));
    ASSERT_TRUE(_scenes->registerScene(kStudioPath, _studio));
    ASSERT_TRUE(_scenes->loadScene(studioId()));

    _show = std::make_shared<PhSceneComposite>();
    _show->setName("Show");
    _canvasNode =
        _show->rootLayer()->addChild(std::make_unique<PhLayer>("Program"));
    _canvasNode->setSize({32.0f, 32.0f});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    _canvas = canvas.get();
    _canvasNode->addComponent(std::move(canvas));
    auto *layerNode =
        _canvasNode->addChild(std::make_unique<PhLayer>("Camera"));
    layerNode->setSize({32.0f, 32.0f});
    auto layer = std::make_shared<PhCameraSourceLayerComponent>();
    _layer = layer.get();
    layerNode->addComponent(std::move(layer));
    layerNode->addComponent(std::make_shared<PhRendererLayerComponent>());
    ASSERT_TRUE(_scenes->registerScene(kShowPath, _show));
    ASSERT_TRUE(_scenes->loadScene(showId()));
  }

  void TearDown() override {
    if (!_engineReady)
      return;
    if (auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>())
      outputs->clear();
    PhSceneBoard::setOutputScenes({});
    _scenes->unregisterScene(kShowPath);
    _scenes->unregisterScene(kStudioPath);
    _show.reset();
    _studio.reset();
    if (auto *resources =
            PhEngine::instance().findSubsystem<PhResourceServer>())
      for (const auto &id : _materials)
        resources->destroy(id);
    _materials.clear();
  }

  std::string studioId() const { return _scenes->getSceneId(kStudioPath); }
  std::string showId() const { return _scenes->getSceneId(kShowPath); }
  std::shared_ptr<PhSceneRuntime> studio() const {
    return _scenes->findRuntimeForSceneId(studioId());
  }
  std::shared_ptr<PhSceneRuntime> show() const {
    return _scenes->findRuntimeForSceneId(showId());
  }

  // An edit the way the editor makes one -- a task, after which the scene
  // publishes what it now refers to -- and the dependencies worked out again,
  // as the main thread does every frame.
  void edit(PhSceneRuntime &runtime, const std::function<void()> &change) {
    ASSERT_TRUE(runtime.runTaskSync([&](PhScene &) { change(); }));
    PhSceneBoard::refreshDependencies();
  }

  // The show's layer showing the studio's camera.
  void pointLayer() {
    edit(*show(), [&] { _layer->setSourceCamera(_camera->id()); });
  }

  // The studio's screen showing a render texture the show's canvas draws.
  void showCanvasOnStudioScreen() {
    auto texture = std::make_shared<PhRenderTextureResource>();
    texture->setName("Program Feed");
    _keepAlive.push_back(texture);
    edit(*show(), [&] { _canvas->setTargetTexture(texture); });
    // A material asset, as a project has it: the inference looks inside it
    // through the resource server.
    auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
    ASSERT_NE(resources, nullptr);
    auto material =
        resources->create<PhUnlitMaterial3dResource>("materials/program");
    ASSERT_NE(material, nullptr);
    _materials.push_back("materials/program");
    material->setBaseColorMap(PhRef<PhTextureResource>(texture));
    edit(*studio(), [&] { _screen->setMaterialAt(0, material); });
  }

  std::vector<std::string> _materials;

  std::vector<PhSceneDependency> edges(const std::string &up,
                                       const std::string &down) const {
    std::vector<PhSceneDependency> out;
    for (const auto &edge : PhSceneBoard::dependencies())
      if (edge.upstreamSceneId == up && edge.downstreamSceneId == down)
        out.push_back(edge);
    return out;
  }

  static double millisecondsOf(const std::function<void()> &work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double, std::milli>(
               std::chrono::steady_clock::now() - start)
        .count();
  }

  // A fresh source's step, taken a few times, at its quickest. A step that
  // waits waits every time (half a frame); one that does not can still lose a
  // core for a few ms now and then, which is the noise this leaves out.
  double quickestStepWithAFreshSource() {
    show()->update(); // the first step has work of its own
    double quickest = std::numeric_limits<double>::infinity();
    for (int attempt = 0; attempt < 5; ++attempt) {
      PhSceneBoard::stepped(studioId());
      quickest = std::min(quickest, millisecondsOf([&] { show()->update(); }));
    }
    return quickest;
  }
};

bool PhSceneDependencyRender::_engineReady = false;

} // namespace

// ── Inference ────────────────────────────────────────────────────────────────

// A layer showing a camera makes the camera's scene a source of the layer's.
// Nothing is typed in: choosing the camera is the whole of it.
TEST_F(PhSceneDependencyRender, ALayerShowingACameraDependsOnItsScene) {
  pointLayer();
  const auto found = edges(studioId(), showId());
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found.front().kind, PhSceneDependencyKind::CameraFeed);
  EXPECT_EQ(found.front().viaId, _camera->id());
  EXPECT_EQ(found.front().viaName, "Studio / Stage Cam");
  EXPECT_EQ(found.front().policy, PhSceneSyncPolicy::Wait);
}

// A render texture one scene draws and another shows -- here through a
// material on a mesh, a level deeper than the scene's own references.
TEST_F(PhSceneDependencyRender,
       ARenderTextureShownThroughAMaterialIsADependency) {
  showCanvasOnStudioScreen();
  const auto found = edges(showId(), studioId());
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found.front().kind, PhSceneDependencyKind::RenderTexture);
  EXPECT_EQ(found.front().viaName, "Program Feed");
}

// ⚠️ Two scenes each drawing with the other's picture cannot both wait: each
// would wait for the other and both would only time out. The loop is taken as
// it comes, and says why.
TEST_F(PhSceneDependencyRender, ScenesUsingEachOthersPicturesDoNotWait) {
  pointLayer();
  showCanvasOnStudioScreen();
  for (const auto &edge : PhSceneBoard::dependencies()) {
    EXPECT_EQ(edge.policy, PhSceneSyncPolicy::Latest)
        << edge.upstreamSceneId << " -> " << edge.downstreamSceneId;
    EXPECT_FALSE(edge.latestReason.empty());
  }
}

// Waiting for a slower source would hold the scene to its rate.
TEST_F(PhSceneDependencyRender, ASlowerSourceIsNotWaitedFor) {
  edit(*studio(), [&] { _studio->setFrameRate(PhFrameRate::Fps_30); });
  pointLayer();
  const auto found = edges(studioId(), showId());
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found.front().policy, PhSceneSyncPolicy::Latest);
}

// And a scene can be told never to wait.
TEST_F(PhSceneDependencyRender, AScenesOwnSettingCanTurnWaitingOff) {
  edit(*show(), [&] { _show->setWaitForSources(false); });
  pointLayer();
  const auto found = edges(studioId(), showId());
  ASSERT_EQ(found.size(), 1u);
  EXPECT_EQ(found.front().policy, PhSceneSyncPolicy::Latest);
}

// ── Waiting ──────────────────────────────────────────────────────────────────

// The point of waiting: a scene steps right after its source finishes the
// same moment, rather than on whichever side of it its own clock fell.
TEST_F(PhSceneDependencyRender,
       AStepWaitsForItsSourceAndGoesOnTheMomentItIsDone) {
  pointLayer();
  // The source's last picture, now older than half a frame: its next one is
  // the one to wait for.
  PhSceneBoard::stepped(studioId());
  std::this_thread::sleep_for(std::chrono::milliseconds(12));

  // The source finishes 3ms into the wait: the show goes on then.
  std::thread source([&] {
    std::this_thread::sleep_for(std::chrono::milliseconds(3));
    PhSceneBoard::stepped(studioId());
  });
  const double waited = millisecondsOf([&] { show()->update(); });
  source.join();
  EXPECT_GE(waited, 2.5) << "the step did not wait for its source";
  EXPECT_LT(waited, 8.0) << "the step did not go on once its source was done";
}

// ⚠️ And a source that finished just now is used as it is: waiting for its
// next step would put this scene a whole frame behind it.
TEST_F(PhSceneDependencyRender, AFreshSourceIsUsedWithoutWaiting) {
  pointLayer();
  EXPECT_LT(quickestStepWithAFreshSource(), 4.0)
      << "the step waited for a source it already had";
}

// ⚠️ Two things shown from one source scene are one source to wait for. Taken
// one at a time, the second found the step the first had just taken already
// seen, and waited for the one after it.
TEST_F(PhSceneDependencyRender, TwoPicturesFromOneSceneAreWaitedForOnce) {
  pointLayer();
  PhCameraComponent3d *wide = nullptr;
  edit(*studio(), [&] {
    auto *node =
        _studio->rootNode()->addChild(std::make_unique<PhNode3d>("Wide Cam"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    wide = camera.get();
    node->addComponent(std::move(camera));
  });
  edit(*show(), [&] {
    auto *node = _canvasNode->addChild(std::make_unique<PhLayer>("Wide"));
    node->setSize({32.0f, 32.0f});
    auto layer = std::make_shared<PhCameraSourceLayerComponent>();
    layer->setSourceCamera(wide->id());
    node->addComponent(std::move(layer));
    node->addComponent(std::make_shared<PhRendererLayerComponent>());
  });
  ASSERT_EQ(edges(studioId(), showId()).size(), 2u);
  EXPECT_LT(quickestStepWithAFreshSource(), 4.0)
      << "the second picture waited for the next step";
}

// ⚠️ A source that does not step at all costs at most half a frame once -- not
// half a frame on every step from then on.
TEST_F(PhSceneDependencyRender, AStalledSourceIsNotWaitedForAgain) {
  pointLayer();
  std::this_thread::sleep_for(std::chrono::milliseconds(12));

  const double first = millisecondsOf([&] { show()->update(); });
  EXPECT_GE(first, 6.0) << "half a frame at 60fps was not waited";
  const double second = millisecondsOf([&] { show()->update(); });
  EXPECT_LT(second, 4.0) << "a stalled source held the scene up again";
}

// ⚠️ On its own thread, a scene with a source at its own rate is stepped by
// that source: each step comes right after the source's, wherever the source's
// steps fall. Left to its own clock it would decide each frame whether to wait,
// and near the line between waiting and not its steps jumped by half a frame --
// a repeat and a skip at the output each time.
TEST_F(PhSceneDependencyRender, AThreadedSceneStepsRightAfterItsSource) {
  pointLayer();
  PhSceneBoard::stepped(studioId());
  show()->setThreaded(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  // The source's steps, a frame apart give or take a few milliseconds: the
  // spread a loaded machine has, and enough to cross that line both ways.
  constexpr int kSteps = 30;
  constexpr int kDrift[] = {0, 3, -4, 6, -2, 5, -6, 1};
  double worst = 0.0;
  for (int i = 0; i < kSteps; ++i) {
    std::this_thread::sleep_for(std::chrono::microseconds(
        16'667 + kDrift[i % std::size(kDrift)] * 1000));
    const uint64_t seen = PhSceneBoard::stepCount(showId());
    PhSceneBoard::stepped(studioId());
    const double after = millisecondsOf([&] {
      PhSceneBoard::waitForStep(showId(), seen,
                                std::chrono::steady_clock::now() +
                                    std::chrono::milliseconds(40));
    });
    if (i >= 2) // the first steps catch up with the schedule
      worst = std::max(worst, after);
  }
  show()->setThreaded(false);
  EXPECT_LT(worst, 6.0) << "the scene did not step right after its source";
}

// And one whose source stops stepping keeps going at its own rate -- not at
// the rate of its wait for a late source.
TEST_F(PhSceneDependencyRender, AThreadedSceneKeepsItsRateWhenItsSourceStops) {
  pointLayer();
  PhSceneBoard::stepped(studioId());
  show()->setThreaded(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(100));

  const uint64_t before = PhSceneBoard::stepCount(showId());
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const uint64_t steps = PhSceneBoard::stepCount(showId()) - before;
  show()->setThreaded(false);
  // 30 at 60fps; 20 would be a frame and a half each.
  EXPECT_GE(steps, 27u);
  EXPECT_LE(steps, 33u);
}

// ── The display ──────────────────────────────────────────────────────────────

// A scene whose pictures go out on a display draws for that display, and so
// does every scene it waits for: they time their steps by its refresh.
TEST_F(PhSceneDependencyRender, AScenesSourcesDrawForTheDisplayItGoesOutOn) {
  pointLayer();
  auto clock = PhDisplayClock::manual();
  PhSceneBoard::setOutputScenes({{showId(), clock}});
  EXPECT_EQ(PhSceneBoard::displayClockOf(showId()), clock);
  EXPECT_EQ(PhSceneBoard::displayClockOf(studioId()), clock)
      << "the source does not draw for the display";

  // Unless told to keep its own clock.
  edit(*studio(), [&] { _studio->setFollowDisplay(false); });
  EXPECT_EQ(PhSceneBoard::displayClockOf(studioId()), nullptr);
  // Or not waited for: it then draws for nobody in particular.
  edit(*studio(), [&] { _studio->setFollowDisplay(true); });
  edit(*show(), [&] { _show->setWaitForSources(false); });
  EXPECT_EQ(PhSceneBoard::displayClockOf(studioId()), nullptr);
}

// A scene whose pictures another scene sends out goes out too -- whether or
// not that scene waits for it, and whether or not the output has a display to
// time by. Its editor previews are then held back for the output's sake.
TEST_F(PhSceneDependencyRender, AScenesSourcesFeedItsOutput) {
  pointLayer();
  EXPECT_FALSE(PhSceneBoard::feedsOutput(studioId()));
  PhSceneBoard::setOutputScenes({{showId(), nullptr}});
  EXPECT_TRUE(PhSceneBoard::feedsOutput(showId()));
  EXPECT_TRUE(PhSceneBoard::feedsOutput(studioId()));
  EXPECT_EQ(PhSceneBoard::displayClockOf(studioId()), nullptr)
      << "no display to time by";
  edit(*show(), [&] { _show->setWaitForSources(false); });
  EXPECT_TRUE(PhSceneBoard::feedsOutput(studioId()));
}

// ⚠️ On its own thread, such a scene keeps its place in the display's refresh.
// A 60fps scene on its own clock slides through a 60.3Hz display by 5ms a
// second, and each time its frames cross a blank one is shown twice and the
// next never.
TEST_F(PhSceneDependencyRender, AThreadedSceneKeepsItsPlaceInTheRefresh) {
  constexpr int64_t kPeriod = 16'580'000; // 60.3Hz: 0.5% off the scene's 60
  auto clock = PhDisplayClock::manual();
  PhSceneBoard::setOutputScenes({{showId(), clock}});
  const int64_t start = PhHostClock::now();
  std::atomic<bool> stop{false};
  std::thread display([&] {
    // A display's blanks do not wander: the thread standing in for one asks
    // to be on time. Left to macOS its sleeps end anywhere within 4ms, and
    // now and then 10ms late, and the clock was being handed a display no
    // display is like.
    PhThread::setCurrentThreadPunctual();
    const auto origin =
        std::chrono::steady_clock::time_point(std::chrono::nanoseconds(start));
    for (int64_t k = 1; !stop; ++k) {
      std::this_thread::sleep_until(origin +
                                    std::chrono::nanoseconds(k * kPeriod));
      clock->blanked(PhHostClock::now());
    }
  });
  show()->setThreaded(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(1000));

  // Where in the refresh each step ends, over two seconds.
  std::vector<double> phases;
  uint64_t seen = PhSceneBoard::stepCount(showId());
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < until) {
    if (!PhSceneBoard::waitForStep(showId(), seen,
                                   std::chrono::steady_clock::now() +
                                       std::chrono::milliseconds(100)))
      continue;
    seen = PhSceneBoard::stepCount(showId());
    const int64_t at = PhSceneBoard::lastStepTimeNs(showId());
    phases.push_back(static_cast<double>((at - start) % kPeriod));
  }
  show()->setThreaded(false);
  stop = true;
  display.join();
  PhSceneBoard::setOutputScenes({});

  ASSERT_GT(phases.size(), 100u);
  EXPECT_NEAR(static_cast<double>(phases.size()), 2e9 / kPeriod, 4.0)
      << "not a step per refresh";
  // The narrowest stretch of the refresh holding every step's end: the
  // refresh less its widest gap between two of them, round the end too.
  std::sort(phases.begin(), phases.end());
  double widestGap = phases.front() + kPeriod - phases.back();
  for (size_t i = 1; i < phases.size(); ++i)
    widestGap = std::max(widestGap, phases[i] - phases[i - 1]);
  EXPECT_LT((kPeriod - widestGap) / 1e6, 5.0)
      << "the steps slid through the refresh";
}

// ── What reaches the output ──────────────────────────────────────────────────

// An output on a canvas showing a camera counts its frames back to the
// camera's: stepped in order, every studio frame reaches it once.
TEST_F(PhSceneDependencyRender, AnOutputCountsItsFramesBackToTheCamera) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>();
  ASSERT_NE(resources, nullptr);
  ASSERT_NE(outputs, nullptr);
  auto device = resources->create<SinkOutputResource>("devices/sink");
  ASSERT_NE(device, nullptr);
  pointLayer();
  edit(*show(), [&] {
    auto output = std::make_shared<PhOutputLayerComponent>();
    output->setTarget(PhRef<PhOutputResource>(device));
    output->setOutputEnabled(true);
    _canvasNode->addComponent(std::move(output));
  });
  outputs->present(); // builds the output
  // Playing, so the studio draws a new picture every step: a scene holding
  // still draws nothing new, and every frame would rightly count as repeated.
  ASSERT_TRUE(_scenes->startScene(studioId()));

  // Long enough for the feed to come up, then counted from a clean start.
  for (int i = 0; i < 4; ++i) {
    studio()->update();
    show()->update();
    outputs->present();
  }
  outputs->resetOutputStats();
  constexpr int kFrames = 10;
  for (int i = 0; i < kFrames; ++i) {
    studio()->update();
    show()->update();
    outputs->present();
  }

  const auto stats = outputs->outputStats();
  ASSERT_EQ(stats.size(), 1u);
  if (stats.front().framesShown == 0)
    GTEST_SKIP() << "nothing was rendered (no GPU)";
  EXPECT_EQ(stats.front().framesShown, static_cast<uint64_t>(kFrames));
  EXPECT_EQ(stats.front().originSceneId, studioId())
      << "the frames were not traced back to the camera's scene";
  EXPECT_GT(stats.front().latencyAvgMs, 0.0);
  EXPECT_GE(stats.front().latencyAvgMs, stats.front().handoverAvgMs)
      << "the camera's frame cannot be younger than the canvas showing it";
  EXPECT_EQ(stats.front().repeatedFrames, 0u);
  EXPECT_EQ(stats.front().skippedFrames, 0u);

  // The show stands still, so it has nothing to draw while the studio is late:
  // what is missing then is counted all the same.
  const uint64_t missing = stats.front().droppedFrames;
  show()->update();
  outputs->present();
  EXPECT_EQ(outputs->outputStats().front().framesShown,
            static_cast<uint64_t>(kFrames));
  std::this_thread::sleep_for(std::chrono::milliseconds(200));
  studio()->update();
  show()->update();
  outputs->present();
  EXPECT_GE(outputs->outputStats().front().droppedFrames, missing + 5u);
  outputs->resetOutputStats();
  ASSERT_TRUE(_scenes->startScene(showId()));
  studio()->update();
  show()->update();
  outputs->present();

  // Playing and stepped twice with nothing new from the studio it shows the
  // same camera frame twice -- the stutter the statistics are there to catch.
  show()->update();
  outputs->present();
  EXPECT_EQ(outputs->outputStats().front().repeatedFrames, 1u);

  resources->destroy("devices/sink");
}

// Frames missing from the motion count as dropped, whoever was late; a scene
// that stands still owes none.
TEST_F(PhSceneDependencyRender,
       AnOutputCountsTheFramesMissingWhileItsScenePlays) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>();
  ASSERT_NE(resources, nullptr);
  ASSERT_NE(outputs, nullptr);
  auto device = resources->create<SinkOutputResource>("devices/dropping-sink");
  ASSERT_NE(device, nullptr);
  edit(*show(), [&] {
    _show->setFrameRate(PhFrameRate::Fps_60);
    auto output = std::make_shared<PhOutputLayerComponent>();
    output->setTarget(PhRef<PhOutputResource>(device));
    output->setOutputEnabled(true);
    _canvasNode->addComponent(std::move(output));
  });
  outputs->present(); // builds the output
  const auto step = [&](int afterMs) {
    std::this_thread::sleep_for(std::chrono::milliseconds(afterMs));
    // Something to draw, playing or not.
    show()->runTaskSync([&](PhScene &) { _canvasNode->setName("Program"); });
    show()->update();
    outputs->present();
  };
  step(0);
  outputs->resetOutputStats();
  step(0);
  if (outputs->outputStats().front().framesShown == 0)
    GTEST_SKIP() << "nothing was rendered (no GPU)";

  step(200);
  EXPECT_EQ(outputs->outputStats().front().droppedFrames, 0u)
      << "counted while the scene stood still";

  ASSERT_TRUE(_scenes->startScene(show()->scene()->id()));
  step(0);
  const uint64_t before = outputs->outputStats().front().droppedFrames;
  step(200); // twelve frames of 60: eleven are missing
  const uint64_t missing =
      outputs->outputStats().front().droppedFrames - before;
  EXPECT_GE(missing, 11u);
  EXPECT_LE(missing, 40u);

  resources->destroy("devices/dropping-sink");
}

// A measurement rather than a check: both scenes on their own threads at 60fps
// and the output worker presenting, as in a show, once with the show waiting
// for the studio and once without. Prints what the output saw. Run by hand:
//   PhSceneDependencyRenderTest --gtest_also_run_disabled_tests
//     --gtest_filter=*Measure*
TEST_F(PhSceneDependencyRender, DISABLED_MeasureALiveRunWithAndWithoutWaiting) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  auto *outputs = PhEngine::instance().findSubsystem<PhOutputServer>();
  auto device =
      resources->create<WorkerSinkOutputResource>("devices/worker-sink");
  ASSERT_NE(device, nullptr);
  pointLayer();
  edit(*show(), [&] {
    auto output = std::make_shared<PhOutputLayerComponent>();
    output->setTarget(PhRef<PhOutputResource>(device));
    output->setOutputEnabled(true);
    _canvasNode->addComponent(std::move(output));
  });
  outputs->present();
  ASSERT_TRUE(_scenes->startScene(studioId()));

  // The phase between the two clocks is whatever their threads started at.
  // Studio first: the show steps just after it (the lucky case). Show first:
  // the studio finishes just after the show has already drawn (the case where
  // taking the latest picture means one a whole frame old).
  const auto run = [&](bool wait, bool studioFirst, const char *label) {
    edit(*show(), [&] { _show->setWaitForSources(wait); });
    studio()->setThreaded(false);
    show()->setThreaded(false);
    auto &first = studioFirst ? *studio() : *show();
    auto &second = studioFirst ? *show() : *studio();
    first.setThreaded(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    second.setThreaded(true);
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    outputs->resetOutputStats();
    std::this_thread::sleep_for(std::chrono::seconds(4));
    const auto stats = outputs->outputStats();
    ASSERT_EQ(stats.size(), 1u);
    const auto &s = stats.front();
    std::printf("[%s] frames %llu | latency avg %.2f ms max %.2f ms | "
                "handover avg %.2f ms | repeated %llu skipped %llu | "
                "interval avg %.2f jitter %.2f max %.2f ms | retried %llu\n",
                label, static_cast<unsigned long long>(s.framesShown),
                s.latencyAvgMs, s.latencyMaxMs, s.handoverAvgMs,
                static_cast<unsigned long long>(s.repeatedFrames),
                static_cast<unsigned long long>(s.skippedFrames),
                s.intervalAvgMs, s.intervalJitterMs, s.intervalMaxMs,
                static_cast<unsigned long long>(s.retriedPresents));
  };
  run(false, true, "latest, studio first");
  run(true, true, "wait,   studio first");
  run(false, false, "latest, show first  ");
  run(true, false, "wait,   show first  ");

  studio()->setThreaded(false);
  show()->setThreaded(false);
  resources->destroy("devices/worker-sink");
}
