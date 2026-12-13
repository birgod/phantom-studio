#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <device/sensor/PhSensors.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <media/PhMediaService.hpp>
#include <media/PhMediaSource.hpp>
#include <output/PhOutputServer.hpp>
#include <output/PhOutputTarget.hpp>
#include <render/PhOutputCompositor.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhShadowCatcherMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <resource/output/PhOutputResource.hpp>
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
#include <scene/composite/components/PhOutputLayerComponent.hpp>
#include <scene/composite/components/PhPlateSourceLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// A picture split for an external keyer: fill on one cable, key on another.
// What has to hold is what the keyer makes of them, and that the two are of one
// frame.
namespace {

constexpr const char *kStudioPath = "fill_key_studio.scene";
constexpr const char *kShowPath = "fill_key_show.scene";
constexpr int kWidth = 320;
constexpr int kHeight = 180;

// Where a present came among all the test's presents, and the bar's column in
// what it drew.
struct Shown {
  uint64_t order = 0;
  float column = -1.0f;
};
std::atomic<uint64_t> gPresents{0};

// A device that reads back what reached it: fill, key or a whole picture.
struct Received {
  std::mutex mutex;
  std::shared_ptr<PhImage> image;
  std::vector<Shown> shown;
  uint64_t presents = 0;
};

float barColumn(const PhImage &image) {
  const uint8_t *row =
      image.data() + static_cast<size_t>(kHeight / 2) * kWidth * 4;
  float first = -1.0f, last = -1.0f;
  for (int x = 0; x < kWidth; ++x)
    if (row[x * 4 + 1] > 128) {
      if (first < 0.0f)
        first = static_cast<float>(x);
      last = static_cast<float>(x);
    }
  return first < 0.0f ? -1.0f : 0.5f * (first + last);
}

class ReadingTarget : public PhOutputTarget {
public:
  ReadingTarget(std::shared_ptr<Received> received, bool onWorker, int delayMs)
      : _received(std::move(received)), _worker(onWorker), _delayMs(delayMs) {}
  bool open() override { return true; }
  // On the worker it may be presenting when the main thread closes it (see
  // PhOutputTargetCaps::selfSynchronized): the texture went out from under a
  // download in progress, and the test crashed on its way out.
  void close() override {
    std::lock_guard lock(_presentMutex);
    _texture.reset();
  }
  PhOutputTargetCaps caps() const override {
    PhOutputTargetCaps caps;
    caps.requiresMainThread = !_worker;
    // Keeping its own hours as a card would: the lock only around the reading.
    caps.selfSynchronized = _worker;
    return caps;
  }
  void present(PhOutputCompositor &compositor,
               const std::vector<PhOutputFeed> &layers) override {
    const uint64_t order = gPresents++;
    if (_delayMs > 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(_delayMs));
    auto image =
        std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA8);
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    {
      std::lock_guard presentLock(_presentMutex);
      std::lock_guard lock(PhGpuServer::renderMutex());
      if (!_texture) {
        _texture = gs->getDevice()->newTexture();
        _texture->setType(PhGpuTextureType::Texture2D);
        _texture->setFormat(PhGpuTextureFormat::RGBA8);
        _texture->setUsage(PhGpuTextureUsage::ColorTarget |
                           PhGpuTextureUsage::Sampler);
        _texture->setSize(kWidth, kHeight);
        _texture->setMipLevels(1);
        ASSERT_TRUE(_texture->create());
      }
      auto cb = gs->getDevice()->acquireCommandBuffer();
      compositor.render(*cb, *_texture, layers,
                        PhColor(0.0f, 0.0f, 0.0f, 0.0f));
      _texture->download(*cb, image->data());
    }
    std::lock_guard lock(_received->mutex);
    _received->shown.push_back({order, barColumn(*image)});
    _received->image = std::move(image);
    ++_received->presents;
  }

private:
  std::shared_ptr<Received> _received;
  bool _worker;
  int _delayMs;
  std::mutex _presentMutex;
  std::unique_ptr<PhGpuTexture> _texture;
};

class ReadingDevice : public PhOutputResource {
public:
  std::shared_ptr<Received> received = std::make_shared<Received>();
  bool onWorker = false;
  int delayMs = 0;
  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &) override {
    return std::make_unique<ReadingTarget>(received, onWorker, delayMs);
  }
  PhVector2i defaultResolution() const override { return {kWidth, kHeight}; }
};

class PlainPlate : public PhMediaSource {
public:
  bool open() override { return true; }
  void close() override {}
  bool isOpen() const override { return true; }
  uint64_t frameCount() const override { return _count; }
  PhVideoFrame acquireFrame() override {
    std::lock_guard lock(_mutex);
    return _frame;
  }
  void publish(uint8_t red, uint8_t green, uint8_t blue) {
    auto image =
        std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA8);
    uint8_t *p = image->data();
    for (int i = 0; i < kWidth * kHeight; ++i) {
      p[i * 4] = red;
      p[i * 4 + 1] = green;
      p[i * 4 + 2] = blue;
      p[i * 4 + 3] = 255;
    }
    std::lock_guard lock(_mutex);
    _frame = phVideoFrameFromImage(std::move(image));
    ++_count;
  }

private:
  std::mutex _mutex;
  PhVideoFrame _frame;
  std::atomic<uint64_t> _count{0};
};

class PlainPlateResource : public PhDeviceResource {
public:
  PlainPlateResource() {
    setServices(
        {std::make_shared<PhMediaService>([this] { return openSource(); })});
  }
  std::shared_ptr<PlainPlate> source = std::make_shared<PlainPlate>();
  std::shared_ptr<PhMediaSource> openSource() { return source; }
};

class Tracker : public PhSensorSourceResource {
public:
  std::shared_ptr<PhPoseSensor> pose =
      std::make_shared<PhPoseSensor>("Pose", 8);
  Tracker() { setSensors({pose}); }
  void at(float x) {
    PhPoseFrame frame;
    frame.position = PhVector3f(x, 0.0f, 0.0f);
    pose->publish(frame);
  }
};

class PhFillKeyRender : public ::testing::Test {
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
  PhOutputServer *_outputs = nullptr;
  PhResourceServer *_resources = nullptr;
  std::shared_ptr<PhScene3d> _studio;
  std::shared_ptr<PhSceneComposite> _show;
  std::shared_ptr<Tracker> _tracker = std::make_shared<Tracker>();
  std::vector<std::shared_ptr<void>> _keep;
  std::vector<std::string> _devices;
  PhCameraComponent3d *_camera = nullptr;
  PhLayer *_keyedCanvas = nullptr;

  std::shared_ptr<PhMaterial3dResource> colour(float r, float g, float b,
                                               float a = 1.0f) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(r, g, b, a));
    material->setTransparent(a < 1.0f);
    material->setDoubleSided(false);
    return material;
  }

  void box(const PhVector3f &at, const PhVector3f &size,
           std::shared_ptr<PhMaterial3dResource> material) {
    _keep.push_back(material);
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()));
    _keep.push_back(mesh);
    auto nodeOwned = std::make_unique<PhNode3d>("Box");
    auto *node = nodeOwned.get();
    node->transform().setPosition(at);
    _studio->getRootNode()->addChild(std::move(nodeOwned));
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(component));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
  }

  PhLayer *canvas(const char *name, bool transparent) {
    auto *node =
        _show->getRootLayer()->addChild(std::make_unique<PhLayer>(name));
    node->setSize({static_cast<float>(kWidth), kHeight});
    auto component = std::make_shared<PhCanvasLayerComponent>();
    if (transparent)
      component->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    node->addComponent(std::move(component));
    return node;
  }

  void cgLayer(PhLayer *under) {
    auto *node = under->addChild(std::make_unique<PhLayer>("CG"));
    node->setSize({static_cast<float>(kWidth), kHeight});
    auto layer = std::make_shared<PhCameraSourceLayerComponent>();
    layer->setSourceCamera(_camera->getId());
    node->addComponent(std::move(layer));
    node->addComponent(std::make_shared<PhRendererLayerComponent>());
  }

  void SetUp() override {
    auto *gs =
        _ready ? PhEngine::getInstance().findSubsystem<PhGpuServer>() : nullptr;
    if (!gs || !gs->getDevice())
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    _scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    _outputs = PhEngine::getInstance().findSubsystem<PhOutputServer>();
    _resources = PhEngine::getInstance().findSubsystem<PhResourceServer>();
    ASSERT_TRUE(_scenes && _outputs && _resources);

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
    tracked->setDevice(PhRef<PhSensorSourceResource>(_tracker));
    cameraNode->addComponent(std::move(tracked));

    _show = std::make_shared<PhSceneComposite>();
    _show->setName("Show");
    _keyedCanvas = canvas("For the keyer", true);
    cgLayer(_keyedCanvas);
  }

  void open() {
    ASSERT_TRUE(_scenes->registerScene(kStudioPath, _studio));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kStudioPath)));
    ASSERT_TRUE(_scenes->registerScene(kShowPath, _show));
    ASSERT_TRUE(_scenes->loadScene(_scenes->getSceneId(kShowPath)));
    PhSceneBoard::refreshDependencies();
  }

  void TearDown() override {
    if (!_ready || !_scenes)
      return;
    _outputs->clear();
    PhSceneBoard::setOutputScenes({});
    _scenes->unregisterScene(kShowPath);
    _scenes->unregisterScene(kStudioPath);
    _show.reset();
    _studio.reset();
    for (const auto &id : _devices)
      _resources->destroy(id);
  }

  std::shared_ptr<PhSceneRuntime> studio() const {
    return _scenes->getRuntimeForSceneId(_scenes->getSceneId(kStudioPath));
  }
  std::shared_ptr<PhSceneRuntime> show() const {
    return _scenes->getRuntimeForSceneId(_scenes->getSceneId(kShowPath));
  }

  std::shared_ptr<ReadingDevice> device(const std::string &name, bool onWorker,
                                        int delayMs = 0) {
    auto created = _resources->create<ReadingDevice>("devices/" + name);
    created->onWorker = onWorker;
    created->delayMs = delayMs;
    _devices.push_back("devices/" + name);
    return created;
  }

  void output(PhLayer *on, const std::shared_ptr<ReadingDevice> &to,
              PhOutputSignal signal) {
    auto component = std::make_shared<PhOutputLayerComponent>();
    component->setTarget(PhRef<PhOutputResource>(to));
    component->setSignal(signal);
    component->setOutputEnabled(true);
    on->addComponent(std::move(component));
  }

  void run(int steps) {
    for (int i = 0; i < steps; ++i) {
      studio()->stepOnce();
      show()->stepOnce();
      _outputs->present();
    }
  }
};

bool PhFillKeyRender::_ready = false;

} // namespace

// Half-covering red: the key says half, the shaped fill is the colour at half,
// the unshaped one the colour itself. Nothing covers elsewhere.
TEST_F(PhFillKeyRender, EachSignalIsItsPartOfThePicture) {
  box({0.0f, 0.0f, 4.0f}, {3.0f, 3.0f, 0.1f}, colour(1.0f, 0.2f, 0.2f, 0.5f));
  auto picture = device("picture", false);
  auto fill = device("fill", false);
  auto unshaped = device("unshaped", false);
  auto key = device("key", false);
  output(_keyedCanvas, picture, PhOutputSignal::Picture);
  output(_keyedCanvas, fill, PhOutputSignal::Fill);
  output(_keyedCanvas, unshaped, PhOutputSignal::UnshapedFill);
  output(_keyedCanvas, key, PhOutputSignal::Key);
  open();
  run(5);

  ASSERT_GT(key->received->presents, 0u);
  const auto pixel = [](const ReadingDevice &d, int x, int y) {
    const uint8_t *p =
        d.received->image->data() + (static_cast<size_t>(y) * kWidth + x) * 4;
    return std::array<int, 4>{p[0], p[1], p[2], p[3]};
  };
  const auto k = pixel(*key, kWidth / 2, kHeight / 2);
  const auto f = pixel(*fill, kWidth / 2, kHeight / 2);
  const auto u = pixel(*unshaped, kWidth / 2, kHeight / 2);
  EXPECT_NEAR(k[0], 128, 4) << "half covered";
  EXPECT_EQ(k[0], k[1]);
  EXPECT_EQ(k[0], k[2]);
  EXPECT_GT(u[0], 180) << "the colour itself";
  EXPECT_NEAR(f[0], u[0] * k[0] / 255, 4) << "the colour, scaled by the key";
  EXPECT_NEAR(pixel(*picture, kWidth / 2, kHeight / 2)[0], f[0], 2);
  // Opaque pictures of their own: a cable carries no alpha.
  EXPECT_EQ(f[3], 255);
  EXPECT_EQ(k[3], 255);

  const auto keyOutside = pixel(*key, 2, 2);
  const auto fillOutside = pixel(*fill, 2, 2);
  EXPECT_EQ(keyOutside[0], 0);
  EXPECT_EQ(fillOutside[0], 0);
  EXPECT_EQ(fillOutside[3], 255);
}

// What a keyer makes of fill and key over the camera's picture is what our own
// composite makes of the same picture: opaque CG, glass, and a shadow.
TEST_F(PhFillKeyRender, AKeyerMakesWhatOurOwnCompositeMakes) {
  _studio->setAmbientLight(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  box({-1.0f, 0.0f, 5.0f}, {0.6f, 2.0f, 0.1f}, colour(1.0f, 1.0f, 1.0f));
  box({1.2f, 0.0f, 5.0f}, {0.8f, 2.0f, 0.1f}, colour(0.2f, 1.0f, 0.4f, 0.5f));
  auto wall = std::make_shared<PhShadowCatcherMaterial3dResource>();
  box({0.0f, 0.0f, 7.0f}, {40.0f, 40.0f, 0.1f}, wall);
  auto sunNodeOwned = std::make_unique<PhNode3d>("Sun");
  auto *sunNode = sunNodeOwned.get();
  sunNode->transform().setRotation(PhQuaternionf(
      Eigen::Quaternionf(Eigen::AngleAxisf(0.35f, Eigen::Vector3f::UnitY()))));
  _studio->getRootNode()->addChild(std::move(sunNodeOwned));
  auto sun = std::make_shared<PhLightComponent3d>();
  sun->setLightType(PhLightComponent3d::LightType::Directional);
  sun->setIntensity(1.0f);
  sun->setCastShadows(true);
  sunNode->addComponent(std::move(sun));

  auto plate = std::make_shared<PlainPlateResource>();
  plate->source->publish(200, 150, 90);
  _studio->setPlate(PhRef<PhResource>(plate));

  // Our own composite: the plate behind the same CG.
  auto *program = canvas("Program", false);
  auto *plateNode = program->addChild(std::make_unique<PhLayer>("Plate"));
  plateNode->setSize({static_cast<float>(kWidth), kHeight});
  plateNode->addComponent(std::make_shared<PhPlateSourceLayerComponent>());
  plateNode->addComponent(std::make_shared<PhRendererLayerComponent>());
  cgLayer(program);

  auto ours = device("ours", false);
  auto fill = device("fill", false);
  auto key = device("key", false);
  output(program, ours, PhOutputSignal::Picture);
  output(_keyedCanvas, fill, PhOutputSignal::Fill);
  output(_keyedCanvas, key, PhOutputSignal::Key);
  open();
  for (int i = 0; i < 6; ++i) {
    plate->source->publish(200, 150, 90);
    run(1);
  }
  ASSERT_GT(ours->received->presents, 0u);

  const uint8_t kPlate[3] = {200, 150, 90};
  int worst = 0;
  int covered = 0, shadowed = 0;
  for (int x = 0; x < kWidth; ++x) {
    const size_t at = (static_cast<size_t>(kHeight / 2) * kWidth + x) * 4;
    const uint8_t *o = ours->received->image->data() + at;
    const uint8_t *f = fill->received->image->data() + at;
    const uint8_t *k = key->received->image->data() + at;
    covered += k[0] == 255;
    shadowed += k[0] > 8 && k[0] < 250;
    for (int c = 0; c < 3; ++c) {
      const int keyed = f[c] + (255 - k[0]) * kPlate[c] / 255;
      worst = std::max(worst, std::abs(keyed - o[c]));
    }
  }
  EXPECT_GT(covered, 12) << "the opaque bar has to be in the row";
  EXPECT_GT(shadowed, 20) << "the glass and the shadow have to be in the row";
  EXPECT_LE(worst, 3) << "the keyer would not make what the composite makes";
}

// The two cables have to carry one frame. The bar moves all the time, the scene
// draws when it likes, and the key's device runs late on purpose, which is
// where a live read would pick up the next frame.
TEST_F(PhFillKeyRender, FillAndKeyAreOfOneFrame) {
  const bool control = std::getenv("PHANTOM_FILLKEY_CONTROL") != nullptr;
  box({0.0f, 0.0f, 5.0f}, {0.2f, 10.0f, 0.1f}, colour(1.0f, 1.0f, 1.0f));
  auto fill = device("fill", true);
  auto key = device("key", true, 6);
  output(_keyedCanvas, fill,
         control ? PhOutputSignal::Picture : PhOutputSignal::Fill);
  output(_keyedCanvas, key,
         control ? PhOutputSignal::Picture : PhOutputSignal::Key);
  open();
  run(3);
  studio()->setThreaded(true);
  show()->setThreaded(true);

  std::atomic<bool> running{true};
  std::thread mover([&] {
    float t = 0.0f;
    while (running) {
      t += 0.05f;
      _tracker->at(1.5f * std::sin(t));
      std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
  });
  // Until there are passes enough to compare: a macOS runner's sleeps run
  // long, and it presents a quarter as often as Linux does.
  const auto start = std::chrono::steady_clock::now();
  const auto enough = [&] {
    std::lock_guard lock(key->received->mutex);
    return key->received->presents >= 80;
  };
  while (std::chrono::steady_clock::now() - start <
             std::chrono::milliseconds(2500) ||
         (!enough() && std::chrono::steady_clock::now() - start <
                           std::chrono::seconds(10))) {
    _outputs->present();
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
  }
  running = false;
  mover.join();
  show()->setThreaded(false);
  studio()->setThreaded(false);

  std::vector<Shown> fills, keys;
  {
    std::lock_guard a(fill->received->mutex);
    fills = fill->received->shown;
  }
  {
    std::lock_guard b(key->received->mutex);
    keys = key->received->shown;
  }
  // One pass over the targets: the worker presents them one after another in
  // the order their outputs were added, so a key comes right after its fill.
  // Not by time: a slow fill (a software GPU) starts its key nearer the next
  // pass's fill.
  std::map<uint64_t, float> fillAt;
  for (const Shown &f : fills)
    fillAt.emplace(f.order, f.column);
  int compared = 0, split = 0;
  float worst = 0.0f;
  for (const Shown &k : keys) {
    const auto f = k.order > 0 ? fillAt.find(k.order - 1) : fillAt.end();
    if (f == fillAt.end() || f->second < 0.0f || k.column < 0.0f)
      continue;
    ++compared;
    const float apart = std::abs(f->second - k.column);
    worst = std::max(worst, apart);
    split += apart > 1.5f;
  }
  if (control) {
    std::cout << split << " of " << compared
              << " frames split without the copy, worst " << worst << " px\n";
    return;
  }
  EXPECT_GT(compared, 40);
  EXPECT_EQ(split, 0) << "worst " << worst << " px apart";
}
