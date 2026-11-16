#include <PhEngine.hpp>
#include <core/PhFrameStamp.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhShadowCatcherMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhTrackedPoseComponent3d.hpp>
#include <scene/PhSceneBoard.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCameraSourceLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhPlateSourceLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <mutex>
#include <random>
#include <thread>

#include <gtest/gtest.h>

// Broadcast AR stands or falls here: the CG that goes out has to be the CG for
// the frame it goes out with. One frame off and the CG slides across the
// picture on every pan, however good everything else is.
//
// No hardware: frame N of a pretend plate is painted with N as its colour, and
// the pretend tracker's reading for that moment puts a white bar at a column
// made from N. So one read of the composite says which frame is behind which
// CG, and the two have to agree on every read, whatever the timing did.
namespace {

constexpr const char *kStudioPath = "plate_match_studio.scene";
constexpr const char *kShowPath = "plate_match_show.scene";
constexpr int kWidth = 320;
constexpr int kHeight = 180;
constexpr int kCycle = 30;           // frame numbers repeat after this many
constexpr int kLevelsPerFrame = 8;   // the red a frame number paints
constexpr float kPixelsPerFrame = 4; // the columns a frame number moves the bar
constexpr float kBarDistance = 5.0f;
constexpr int64_t kFrameNs = 1'000'000'000LL * 1001 / 60000; // 59.94

float focalPixels() {
  return 0.5f * kHeight / std::tan(0.5f * 60.0f * 3.14159265f / 180.0f);
}

// The pretend capture: frames are published from outside, as a card's callback
// does, and acquired as anything live is.
class PlateSource : public PhMediaSource {
public:
  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }
  uint64_t frameCount() const override {
    std::lock_guard lock(_mutex);
    return _count;
  }
  PhVideoFrame acquireFrame() override {
    std::lock_guard lock(_mutex);
    return _latest;
  }
  void publish(uint64_t number, int64_t takenNs) {
    auto image =
        std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA8);
    const auto red =
        static_cast<uint8_t>(16 + (number % kCycle) * kLevelsPerFrame);
    uint8_t *pixels = image->data();
    for (int i = 0; i < kWidth * kHeight; ++i) {
      pixels[i * 4] = red;
      pixels[i * 4 + 1] = 0;
      pixels[i * 4 + 2] = 0;
      pixels[i * 4 + 3] = 255;
    }
    PhVideoFrame frame = phVideoFrameFromImage(std::move(image));
    frame.sequence = number;
    frame.captureTimeNs = takenNs;
    std::lock_guard lock(_mutex);
    _latest = std::move(frame);
    ++_count;
  }

private:
  mutable std::mutex _mutex;
  PhVideoFrame _latest;
  uint64_t _count = 0;
};

class PlateResource : public PhDeviceResource {
public:
  PlateResource() {
    setServices(
        {std::make_shared<PhMediaService>([this] { return openSource(); })});
  }
  std::shared_ptr<PlateSource> source = std::make_shared<PlateSource>();
  std::shared_ptr<PhMediaSource> openSource() { return source; }
};

class TrackerDevice : public PhSensorSourceResource {
public:
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", 256);
  TrackerDevice() { setSensors({pose}); }
  // Frame `number`'s moment, as heard at `timeNs`.
  void publish(uint64_t number, int64_t timeNs) {
    PhPoseFrame frame;
    frame.stamp.sequence = number;
    frame.stamp.hostTimeNs = timeNs;
    // The camera to the left puts what it looks at to the right.
    const float column =
        kPixelsPerFrame * (static_cast<float>(number % kCycle) - kCycle / 2.0f);
    frame.position =
        PhVector3f(-column * kBarDistance / focalPixels(), 0.0f, 0.0f);
    pose->publish(frame);
  }
};

class PhPlateMatchRender : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }

  PhSceneServer *_scenes = nullptr;
  std::shared_ptr<PhScene3d> _studio;
  std::shared_ptr<PhSceneComposite> _show;
  std::shared_ptr<PlateResource> _plate = std::make_shared<PlateResource>();
  std::shared_ptr<TrackerDevice> _tracker = std::make_shared<TrackerDevice>();
  std::vector<std::shared_ptr<void>> _keep;
  PhCameraComponent3d *_camera = nullptr;
  PhTrackedPoseComponent3d *_tracked = nullptr;
  PhCameraSourceLayerComponent *_layer = nullptr;
  PhPlateSourceLayerComponent *_plateLayer = nullptr;
  PhCanvasLayerComponent *_canvas = nullptr;

  void SetUp() override {
    auto *gs =
        _ready ? PhEngine::getInstance().findSubsystem<PhGpuServer>() : nullptr;
    if (!gs || !gs->getDevice())
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    ASSERT_NE(_scenes, nullptr);

    _studio = std::make_shared<PhScene3d>();
    _studio->setName("Studio");
    _studio->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    auto *cameraNode =
        _studio->getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({kWidth, kHeight});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    _camera = camera.get();
    cameraNode->addComponent(std::move(camera));
    auto tracked = std::make_shared<PhTrackedPoseComponent3d>();
    _tracked = tracked.get();
    tracked->setDevice(PhRef<PhSensorSourceResource>(_tracker));
    cameraNode->addComponent(std::move(tracked));

    // A tall white bar straight ahead.
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setDoubleSided(true);
    _keep.push_back(material);
    auto bar = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(0.2f, 10.0f, 0.01f));
    _keep.push_back(bar);
    auto barNodeOwned = std::make_unique<PhNode3d>("Bar");
    auto *barNode = barNodeOwned.get();
    barNode->transform().setPosition(PhVector3f(0.0f, 0.0f, kBarDistance));
    _studio->getRootNode()->addChild(std::move(barNodeOwned));
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(bar));
    barNode->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    barNode->addComponent(std::move(renderer));
    ASSERT_TRUE(_scenes->registerScene(kStudioPath, _studio));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kStudioPath)));

    _show = std::make_shared<PhSceneComposite>();
    _show->setName("Show");
    auto *canvasNode =
        _show->getRootLayer()->addChild(std::make_unique<PhLayer>("Program"));
    canvasNode->setSize({static_cast<float>(kWidth), kHeight});
    auto canvas = std::make_shared<PhCanvasLayerComponent>();
    _canvas = canvas.get();
    canvasNode->addComponent(std::move(canvas));
    // The last child is the front: the plate goes first.
    auto *plateNode = canvasNode->addChild(std::make_unique<PhLayer>("Plate"));
    plateNode->setSize({static_cast<float>(kWidth), kHeight});
    auto plateLayer = std::make_shared<PhPlateSourceLayerComponent>();
    _plateLayer = plateLayer.get();
    plateNode->addComponent(std::move(plateLayer));
    plateNode->addComponent(std::make_shared<PhRendererLayerComponent>());
    auto *layerNode = canvasNode->addChild(std::make_unique<PhLayer>("CG"));
    layerNode->setSize({static_cast<float>(kWidth), kHeight});
    auto layer = std::make_shared<PhCameraSourceLayerComponent>();
    _layer = layer.get();
    layerNode->addComponent(std::move(layer));
    layerNode->addComponent(std::make_shared<PhRendererLayerComponent>());
    ASSERT_TRUE(_scenes->registerScene(kShowPath, _show));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kShowPath)));

    ASSERT_TRUE(studio()->runTaskSync(
        [&](PhScene &) { _studio->setPlate(PhRef<PhResource>(_plate)); }));
    ASSERT_TRUE(show()->runTaskSync(
        [&](PhScene &) { _layer->setSourceCamera(_camera->getId()); }));
    // Nothing draws a canvas nobody asks for: this is what an output's request
    // looks like.
    PhSceneRenderRequest request;
    request.viewportId = 1;
    request.enabled = true;
    request.width = kWidth;
    request.height = kHeight;
    request.canvasId = canvasNode->getId();
    show()->setRenderRequest(request);
    PhSceneBoard::refreshDependencies();
  }

  void TearDown() override {
    if (!_ready || !_scenes)
      return;
    _scenes->unregisterScene(kShowPath);
    _scenes->unregisterScene(kStudioPath);
    _show.reset();
    _studio.reset();
  }

  std::shared_ptr<PhSceneRuntime> studio() const {
    return _scenes->getRuntimeForSceneId(_scenes->getSceneId(kStudioPath));
  }
  std::shared_ptr<PhSceneRuntime> show() const {
    return _scenes->getRuntimeForSceneId(_scenes->getSceneId(kShowPath));
  }

  // What the composite says: which frame's colour is behind it, and which frame
  // the bar in front of it was drawn for. Empty until both are there.
  struct Reading {
    bool valid = false;
    int plate = -1;
    int cg = -1;
  };
  Reading read() {
    Reading reading;
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    PhGpuTexture *texture = _canvas->getGpuTexture();
    if (!gs || !texture)
      return reading;
    PhImage image(static_cast<int>(texture->width()),
                  static_cast<int>(texture->height()), PhPixelFormat::RGBA8);
    {
      std::lock_guard lock(PhGpuServer::renderMutex());
      auto cb = gs->getDevice()->acquireCommandBuffer();
      if (!cb || !texture->download(*cb, image.data()))
        return reading;
    }
    const uint8_t *row =
        image.data() +
        static_cast<size_t>(image.height() / 2) * image.width() * 4;
    float first = -1.0f, last = -1.0f;
    int red = -1;
    for (int x = 0; x < image.width(); ++x) {
      const uint8_t *p = row + static_cast<size_t>(x) * 4;
      if (p[1] > 128) {
        if (first < 0.0f)
          first = static_cast<float>(x);
        last = static_cast<float>(x);
      } else if (p[1] < 8 && red < 0) {
        red = p[0];
      }
    }
    if (first < 0.0f || red < 0 || red < 16)
      return reading;
    const float column = 0.5f * (first + last) + 0.5f - 0.5f * kWidth;
    reading.plate =
        static_cast<int>(std::lround((red - 16.0f) / kLevelsPerFrame));
    const float frames = column / kPixelsPerFrame + kCycle / 2.0f;
    reading.cg = static_cast<int>(std::lround(frames)) % kCycle;
    reading.valid = true;
    return reading;
  }

  // One frame through, the order things happen on the wire: the tracker hears
  // of the moment first, the picture of it arrives later.
  void arrive(uint64_t number, int64_t startNs, int64_t delayNs) {
    const int64_t takenNs = startNs + static_cast<int64_t>(number) * kFrameNs;
    _tracker->publish(number, takenNs - delayNs);
    _plate->source->publish(number, takenNs);
  }
};

bool PhPlateMatchRender::_ready = false;

} // namespace

// A plate frame and the tracker's reading for it go out together, step by step.
TEST_F(PhPlateMatchRender, TheCgOverAFrameIsTheCgForThatFrame) {
  _tracked->setDelay(0.0);
  const int64_t start = PhFrameStamp::now();
  int compared = 0;
  for (uint64_t n = 1; n <= 40; ++n) {
    arrive(n, start, 0);
    studio()->stepOnce();
    show()->stepOnce();
    const Reading reading = read();
    if (!reading.valid)
      continue;
    ++compared;
    EXPECT_EQ(reading.plate, static_cast<int>(n % kCycle)) << "at frame " << n;
    EXPECT_EQ(reading.cg, reading.plate) << "at frame " << n;
  }
  ASSERT_GT(compared, 0) << "the composite was never readable";
  EXPECT_GT(compared, 30);
  EXPECT_EQ(_plateLayer->getShownSequence(), 40u);
  EXPECT_EQ(_plateLayer->getSkippedFrames(), 0u);
}

// Without the delay, frames are read at the wrong moment: what the comparison
// in the next test would catch.
TEST_F(PhPlateMatchRender, WithoutTheDelayTheCgIsForAnotherMoment) {
  const int64_t delay = kFrameNs * 5 / 2;
  const int64_t start = PhFrameStamp::now();
  int wrong = 0;
  for (uint64_t n = 1; n <= 12; ++n) {
    _tracker->publish(n + 2, start + static_cast<int64_t>(n + 2) * kFrameNs);
    _plate->source->publish(n,
                            start + static_cast<int64_t>(n) * kFrameNs + delay);
    studio()->stepOnce();
    show()->stepOnce();
    const Reading reading = read();
    wrong += reading.valid && reading.cg != reading.plate;
  }
  EXPECT_GT(wrong, 5);
}

// The tracker hears of a moment 2.5 frames before the picture of it arrives.
TEST_F(PhPlateMatchRender, ADelayMeetsATrackerThatIsAhead) {
  const int64_t delay = kFrameNs * 5 / 2;
  ASSERT_TRUE(studio()->runTaskSync([&](PhScene &) {
    _tracked->setDelay(static_cast<double>(delay) * 1e-9);
  }));
  const int64_t start = PhFrameStamp::now();
  for (uint64_t n = 1; n <= 20; ++n) {
    _tracker->publish(n, start + static_cast<int64_t>(n) * kFrameNs);
  }
  int compared = 0;
  for (uint64_t n = 4; n <= 20; ++n) {
    // Taken (and read) 2.5 frames after the tracker heard of it.
    _plate->source->publish(n,
                            start + static_cast<int64_t>(n) * kFrameNs + delay);
    studio()->stepOnce();
    show()->stepOnce();
    const Reading reading = read();
    if (!reading.valid)
      continue;
    ++compared;
    EXPECT_EQ(reading.cg, reading.plate) << "at frame " << n;
  }
  ASSERT_GT(compared, 0) << "the composite was never readable";
}

// A CG scene that misses a frame: the composite stays on the pair it has.
TEST_F(PhPlateMatchRender, ALateSceneBringsItsFrameLateWithIt) {
  const int64_t start = PhFrameStamp::now();
  uint64_t n = 1;
  for (; n <= 5; ++n) {
    arrive(n, start, 0);
    studio()->stepOnce();
    show()->stepOnce();
  }
  Reading before = read();
  ASSERT_TRUE(before.valid) << "the composite was never readable";
  // Newer frames arrive and the show steps, but the studio is not stepping.
  for (int i = 0; i < 3; ++i, ++n) {
    arrive(n, start, 0);
    show()->stepOnce();
    const Reading reading = read();
    ASSERT_TRUE(reading.valid);
    EXPECT_EQ(reading.plate, before.plate) << "a newer frame slid under old CG";
    EXPECT_EQ(reading.cg, before.cg);
  }
  // It steps again: on to the newest, still together, and the ones it missed
  // are counted.
  studio()->stepOnce();
  show()->stepOnce();
  const Reading after = read();
  ASSERT_TRUE(after.valid);
  EXPECT_EQ(after.plate, static_cast<int>((n - 1) % kCycle));
  EXPECT_EQ(after.cg, after.plate);
  EXPECT_EQ(_plateLayer->getSkippedFrames(), 2u);
}

// What the Plate layer is for: the same late scene, with the camera's video on
// a plain Media Player, slides a newer frame under old CG.
TEST_F(PhPlateMatchRender, APlainPlayerLetsThePairSlip) {
  ASSERT_TRUE(show()->runTaskSync([&](PhScene &) {
    PhLayer *node = _plateLayer->getLayer();
    node->removeComponent(_plateLayer);
    _plateLayer = nullptr;
    auto player = std::make_shared<PhMediaPlayerLayerComponent>();
    player->setSource(PhRef<PhResource>(_plate));
    node->addComponent(std::move(player));
  }));
  const int64_t start = PhFrameStamp::now();
  uint64_t n = 1;
  for (; n <= 5; ++n) {
    arrive(n, start, 0);
    studio()->stepOnce();
    show()->stepOnce();
  }
  arrive(n, start, 0);
  show()->stepOnce();
  const Reading reading = read();
  ASSERT_TRUE(reading.valid);
  EXPECT_EQ(reading.plate, static_cast<int>(n % kCycle));
  EXPECT_EQ(reading.cg, static_cast<int>((n - 1) % kCycle));
}

// A show that is behind the studio: it skips the pictures, never splits a pair.
TEST_F(PhPlateMatchRender, ASlowCompositeTakesWholePairs) {
  const int64_t start = PhFrameStamp::now();
  int compared = 0;
  for (uint64_t n = 1; n <= 30; ++n) {
    arrive(n, start, 0);
    studio()->stepOnce();
    if (n % 3 != 0)
      continue;
    show()->stepOnce();
    const Reading reading = read();
    if (!reading.valid)
      continue;
    ++compared;
    EXPECT_EQ(reading.cg, reading.plate) << "at frame " << n;
    EXPECT_EQ(reading.plate, static_cast<int>(n % kCycle)) << "at frame " << n;
  }
  ASSERT_GT(compared, 0) << "the composite was never readable";
}

// Everything at once, as it runs: both scenes on their own threads, a plate and
// a tracker delivered with jitter on theirs, scenes that hitch, and the
// composite looked at as it is.
TEST_F(PhPlateMatchRender, TheyStayTogetherUnderRealTiming) {
  const int64_t delay = kFrameNs * 2;
  ASSERT_TRUE(studio()->runTaskSync([&](PhScene &) {
    _tracked->setDelay(static_cast<double>(delay) * 1e-9);
  }));
  const bool control = std::getenv("PHANTOM_PLATE_CONTROL") != nullptr;
  if (control)
    ASSERT_TRUE(show()->runTaskSync([&](PhScene &) {
      PhLayer *node = _plateLayer->getLayer();
      node->removeComponent(_plateLayer);
      _plateLayer = nullptr;
      auto player = std::make_shared<PhMediaPlayerLayerComponent>();
      player->setSource(PhRef<PhResource>(_plate));
      node->addComponent(std::move(player));
    }));
  studio()->setThreaded(true);
  show()->setThreaded(true);

  std::atomic<bool> running{true};
  std::atomic<uint64_t> sent{0};
  // Far enough apart in time that a late arrival still lands in order.
  const int64_t start = PhFrameStamp::now();
  std::thread wire([&] {
    std::mt19937 random(11);
    std::uniform_int_distribution<int> jitterUs(0, 5000);
    for (uint64_t n = 1; running; ++n) {
      const int64_t takenNs = start + static_cast<int64_t>(n) * kFrameNs;
      std::this_thread::sleep_until(std::chrono::steady_clock::time_point(
          std::chrono::nanoseconds(takenNs - delay + jitterUs(random) * 1000)));
      _tracker->publish(n, takenNs - delay);
      std::this_thread::sleep_until(std::chrono::steady_clock::time_point(
          std::chrono::nanoseconds(takenNs + jitterUs(random) * 1000)));
      _plate->source->publish(n, takenNs);
      sent = n;
    }
  });

  int compared = 0;
  int mismatched = 0;
  constexpr int kLooks = 180;
  for (int look = 0; look < kLooks; ++look) {
    std::this_thread::sleep_for(std::chrono::milliseconds(13));
    // Now and then a scene hitches, for most of two frames.
    if (look % 37 == 36)
      (look % 2 ? studio() : show())->postTask([](PhScene &) {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
      });
    Reading reading;
    ASSERT_TRUE(show()->runTaskSync([&](PhScene &) { reading = read(); }));
    if (!reading.valid)
      continue;
    ++compared;
    if (reading.cg != reading.plate) {
      ++mismatched;
      if (!control)
        ADD_FAILURE() << "look " << look << ": frame " << reading.plate
                      << " behind the CG for frame " << reading.cg;
    }
  }
  running = false;
  wire.join();
  if (control) {
    std::cout << mismatched << " of " << compared
              << " looks split without the Plate layer\n";
    show()->setThreaded(false);
    studio()->setThreaded(false);
    return;
  }
  const std::string status = _plateLayer->getStatus().message;
  const uint64_t shown = _plateLayer->getShownSequence();
  const uint64_t skipped = _plateLayer->getSkippedFrames();
  show()->setThreaded(false);
  studio()->setThreaded(false);

  ASSERT_GT(compared, 0) << "the composite was never readable";
  EXPECT_GT(compared, kLooks / 2);
  EXPECT_EQ(mismatched, 0);
  // It was really moving, not one pair over and over.
  EXPECT_GT(shown, 60u) << status;
  // And kept up, the hitches aside.
  EXPECT_LT(skipped, sent.load() / 4) << status;
}

// All the way into the composite: the stand-in of a real wall behind the bar
// takes its shadow, and the frame darkens there by the light the wall lost.
TEST_F(PhPlateMatchRender, AShadowOnACatcherDarkensTheFrameByTheLightLost) {
  constexpr float kAmbient = 0.5f;
  constexpr float kDirect = 1.0f;
  // The sun 20 degrees off the wall's normal: the bar's shadow lands to the
  // side.
  constexpr float kAngle = 20.0f * 3.14159265f / 180.0f;
  ASSERT_TRUE(studio()->runTaskSync([&](PhScene &) {
    _studio->setAmbientLight(PhColor(kAmbient, kAmbient, kAmbient, 1.0f));
    auto catcher = std::make_shared<PhShadowCatcherMaterial3dResource>();
    _keep.push_back(catcher);
    auto wallMesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(40.0f, 40.0f, 0.1f));
    _keep.push_back(wallMesh);
    auto wallOwned = std::make_unique<PhNode3d>("Wall");
    auto *wall = wallOwned.get();
    wall->transform().setPosition(PhVector3f(0.0f, 0.0f, kBarDistance + 2.0f));
    _studio->getRootNode()->addChild(std::move(wallOwned));
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(wallMesh));
    wall->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, catcher);
    wall->addComponent(std::move(renderer));

    auto sunNodeOwned = std::make_unique<PhNode3d>("Sun");
    auto *sunNode = sunNodeOwned.get();
    sunNode->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(kAngle, Eigen::Vector3f::UnitY()))));
    _studio->getRootNode()->addChild(std::move(sunNodeOwned));
    auto sun = std::make_shared<PhLightComponent3d>();
    sun->setLightType(PhLightComponent3d::LightType::Directional);
    sun->setIntensity(kDirect);
    sun->setCastShadows(true);
    sunNode->addComponent(std::move(sun));
  }));

  // Frame 15: the camera in the middle, and a colour with room to darken.
  const int64_t start = PhFrameStamp::now();
  constexpr uint64_t kFrame = 75; // 75 % 30 == 15: the column at the centre
  for (uint64_t n = kFrame - 3; n <= kFrame; ++n) {
    arrive(n, start, 0);
    studio()->stepOnce();
    show()->stepOnce();
  }
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  PhGpuTexture *texture = _canvas->getGpuTexture();
  ASSERT_NE(texture, nullptr);
  PhImage image(kWidth, kHeight, PhPixelFormat::RGBA8);
  {
    std::lock_guard lock(PhGpuServer::renderMutex());
    auto cb = gs->getDevice()->acquireCommandBuffer();
    ASSERT_TRUE(texture->download(*cb, image.data()));
  }
  // The red a row shows: the frame's, and darkened in the shadow two metres
  // behind the bar. Shadow columns are found from the light, not looked for.
  const uint8_t *row =
      image.data() + static_cast<size_t>(kHeight / 2) * kWidth * 4;
  const int shadowColumn = static_cast<int>(
      kWidth / 2.0f +
      focalPixels() * (2.0f * std::tan(kAngle)) / (kBarDistance + 2.0f));
  const int clearColumn = 8;
  const float plate = row[clearColumn * 4];
  const float shadowed = row[shadowColumn * 4];
  const float direct = kDirect * std::cos(kAngle);
  const float remaining = kAmbient / (kAmbient + direct);
  EXPECT_EQ(plate, 16.0f + 15.0f * kLevelsPerFrame) << "unshadowed: untouched";
  EXPECT_NEAR(shadowed, plate * std::pow(remaining, 1.0f / 2.2f), 3.0f)
      << "the frame darkens by the light lost, in the frame's own encoding";
}

// A plate that stops does not stop the scene.
TEST_F(PhPlateMatchRender, AScenesRateSurvivesAPlateThatStops) {
  const int64_t start = PhFrameStamp::now();
  arrive(1, start, 0);
  studio()->setThreaded(true);
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  const auto id = _scenes->getSceneId(kStudioPath);
  const uint64_t before = PhSceneBoard::stepCount(id);
  std::this_thread::sleep_for(std::chrono::milliseconds(500));
  const uint64_t stepped = PhSceneBoard::stepCount(id) - before;
  studio()->setThreaded(false);
  EXPECT_GT(stepped, 15u) << "a silent plate held the scene back";
}

// A plate stepping faster than the scene's own rate still gets a step each: the
// scene is stepped by the picture, not by its clock.
TEST_F(PhPlateMatchRender, ASceneTakesAStepForEachFrame) {
  ASSERT_TRUE(studio()->runTaskSync(
      [&](PhScene &scene) { scene.setFrameRate(PhFrameRate::Fps_30); }));
  studio()->setThreaded(true);
  const auto id = _scenes->getSceneId(kStudioPath);
  const int64_t start = PhFrameStamp::now();
  for (uint64_t n = 1; n <= 10; ++n)
    arrive(n, start, 0);
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const uint64_t before = PhSceneBoard::stepCount(id);
  constexpr int kFrames = 30;
  for (uint64_t n = 11; n < 11 + kFrames; ++n) {
    std::this_thread::sleep_for(std::chrono::nanoseconds(kFrameNs));
    arrive(n, start, 0);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const uint64_t stepped = PhSceneBoard::stepCount(id) - before;
  studio()->setThreaded(false);
  EXPECT_GE(stepped, kFrames - 3u);
  EXPECT_LE(stepped, kFrames + 6u);
}
