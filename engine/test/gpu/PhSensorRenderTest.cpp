#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhTsdfVolume.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <device/sensor/PhTrackedObjects.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhParticleComponent3d.hpp>
#include <scene/3d/components/PhSensorComponent3d.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>

#include <gtest/gtest.h>

// A sensor placed in a 3D scene, drawn by the real renderer: the points land
// in front of the node, the right way up and the right way round.
namespace {

class PhSensorRender : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};
bool PhSensorRender::_engineReady = false;

// A depth camera that sees a flat wall 2 m away, painted in quadrants as the
// camera sees it: red top-left, green top-right, blue bottom-left, yellow
// bottom-right.
class WallCamera : public PhSensorSourceResource {
public:
  std::shared_ptr<PhDepthSensor> depth =
      std::make_shared<PhDepthSensor>("Depth");

  WallCamera() { setSensors({depth}); }

  void publish() {
    constexpr int w = 96, h = 72;
    auto metres = std::make_shared<PhImage>(w, h, PhPixelFormat::R32F);
    auto color = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
    auto *d = reinterpret_cast<float *>(metres->data());
    for (int y = 0; y < h; ++y)
      for (int x = 0; x < w; ++x) {
        d[y * w + x] = 2.0f;
        const bool top = y < h / 2, left = x < w / 2;
        uint8_t *px = color->data() + (y * w + x) * 3;
        px[0] = (top && left) || (!top && !left) ? 255 : 0;
        px[1] = (top && !left) || (!top && !left) ? 255 : 0;
        px[2] = !top && left ? 255 : 0;
      }
    PhDepthFrame frame;
    frame.depth = metres;
    frame.color = color;
    frame.intrinsics = PhCameraIntrinsics::fromFovY(w, h, 1.0f);
    depth->publish(std::move(frame));
  }
};

// Which quadrant colour a pixel is, or 0.
char quadrantAt(const PhImage &image, int x, int y) {
  const uint8_t *p = image.data() + (y * image.width() + x) * 4;
  const bool r = p[0] > 128, g = p[1] > 128, b = p[2] > 128;
  if (r && !g && !b)
    return 'R';
  if (!r && g && !b)
    return 'G';
  if (!r && !g && b)
    return 'B';
  if (r && g && !b)
    return 'Y';
  return 0;
}

// The colour most common in a block around (cx, cy), ignoring the rest.
char dominantAround(const PhImage &image, int cx, int cy, int radius) {
  int counts[4] = {};
  const char kinds[4] = {'R', 'G', 'B', 'Y'};
  for (int y = cy - radius; y <= cy + radius; ++y)
    for (int x = cx - radius; x <= cx + radius; ++x) {
      if (x < 0 || y < 0 || x >= image.width() || y >= image.height())
        continue;
      const char q = quadrantAt(image, x, y);
      for (int i = 0; i < 4; ++i)
        counts[i] += q == kinds[i];
    }
  int best = 0;
  for (int i = 1; i < 4; ++i)
    if (counts[i] > counts[best])
      best = i;
  return counts[best] > 0 ? kinds[best] : 0;
}

} // namespace

TEST_F(PhSensorRender, ParticlesComeFromWhatItMeasures) {
  PhScene3d scene;
  auto device = std::make_shared<WallCamera>();
  device->publish();
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sensor"));
  node->transform().setPosition({0.0f, 5.0f, 0.0f});
  auto sensor = std::make_shared<PhSensorComponent3d>();
  sensor->setDevice(std::shared_ptr<PhSensorSourceResource>(device));
  node->addComponent(sensor);

  PhParticleSettings settings;
  settings.rate = 0.0f;
  settings.burst = 1000;
  settings.lifetime = PhVector2f(100.0f, 100.0f);
  settings.speed = PhVector2f(0.0f, 0.0f);
  auto asset = std::make_shared<PhParticleResource>();
  asset->setSettings(settings);
  auto emitter = std::make_shared<PhParticleComponent3d>();
  emitter->setParticles(PhRef<PhParticleResource>(asset));
  emitter->setSource(PhRef<PhNode3d>(node));
  scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Emitter"))
      ->addComponent(emitter);
  scene.load();
  emitter->seek(0.1);
  scene.updateContent();
  const auto alive = emitter->system().read();
  ASSERT_EQ(alive.size(), 1000u) << emitter->status().message;
  for (const auto &p : alive) {
    ASSERT_NEAR(p.position[2], 2.0f, 1e-3f);
    // Red and yellow have the most red: top left and bottom right, as the
    // camera sees them, looking along +z with +x to its right.
    const bool top = p.position[1] > 5.0f, left = p.position[0] < 0.0f;
    if (std::abs(p.position[0]) < 0.05f ||
        std::abs(p.position[1] - 5.0f) < 0.05f)
      continue;
    ASSERT_EQ((p.color[0] & 0xffff) != 0, top == left)
        << p.position[0] << ", " << p.position[1];
  }
}

TEST_F(PhSensorRender, PointsLandInFrontOfTheNodeTheRightWayUp) {
  PhScene3d scene;
  auto device = std::make_shared<WallCamera>();
  device->publish();

  // The sensor at the origin, looking down its node's +z as a camera node
  // does.
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sensor"));
  auto sensor = std::make_shared<PhSensorComponent3d>();
  sensor->setDevice(std::shared_ptr<PhSensorSourceResource>(device));
  sensor->setStride(1);
  sensor->setPointSize(8.0f);
  node->addComponent(sensor);
  sensor->loadNode();
  sensor->updateNodeContent();
  ASSERT_EQ(sensor->pointCount(), 96u * 72u);

  // Looked at from just behind the sensor, along the way it looks: the wall
  // should appear as the sensor saw it.
  PhSceneCaptureRequest request;
  request.position = PhVector3f(0.0f, 0.0f, -0.5f);
  request.target = PhVector3f(0.0f, 0.0f, 2.0f);
  request.fieldOfView = 70.0f;
  request.size = 320;
  auto result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  const PhImage &image = *result.image;

  if (const char *dir = std::getenv("PH_SENSOR_SNAPSHOT_DIR"))
    PhWriteImage((std::filesystem::path(dir) / "sensor_render.png").string(),
                 image);

  const int w = image.width(), h = image.height();
  const int r = std::max(2, h / 20);
  EXPECT_EQ(dominantAround(image, w * 3 / 8, h * 3 / 8, r), 'R'); // top-left
  EXPECT_EQ(dominantAround(image, w * 5 / 8, h * 3 / 8, r), 'G'); // top-right
  EXPECT_EQ(dominantAround(image, w * 3 / 8, h * 5 / 8, r), 'B');
  EXPECT_EQ(dominantAround(image, w * 5 / 8, h * 5 / 8, r), 'Y');

  // Seen from in front of the wall, looking back at the sensor, it is the
  // wall's other face: left and right swap, up stays up.
  request.position = PhVector3f(0.0f, 0.0f, 4.5f);
  request.target = PhVector3f(0.0f, 0.0f, 0.0f);
  result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  const PhImage &back = *result.image;
  EXPECT_EQ(dominantAround(back, w * 3 / 8, h * 3 / 8, r), 'G');
  EXPECT_EQ(dominantAround(back, w * 5 / 8, h * 3 / 8, r), 'R');

  sensor->unloadNode();
}

namespace {

// A surface as a SLAM gives it: a wall 2 m ahead, made from what a camera at
// the origin saw of it, red.
class SurfaceSource : public PhSensorSourceResource {
public:
  std::shared_ptr<PhMeshSensor> surface =
      std::make_shared<PhMeshSensor>("Surface");

  SurfaceSource() {
    // In the scene's axes, as a SLAM's map is.
    surface->setToDevice(phSensorOpticalToScene());
    setSensors({surface});
    std::vector<PhPointCloud::Point> points;
    for (int i = -40; i <= 40; ++i)
      for (int j = -40; j <= 40; ++j)
        points.push_back({PhVector3f(i * 0.04f, j * 0.04f, 2.0f),
                          PhColor(0.9f, 0.1f, 0.1f), 0.0f});
    PhPointCloud cloud;
    cloud.setPoints(points);
    PhTsdfVolume volume(0.05f);
    volume.integrate(cloud, PhMatrix4f::Identity());
    PhMeshFrame frame;
    frame.mesh = std::make_shared<const PhMesh3d>(volume.mesh());
    surface->publish(std::move(frame));
  }
};

} // namespace

// The surface is drawn where it was measured, whole, in its colour, and lit on
// the side that is seen: from behind as from where it was measured.
TEST_F(PhSensorRender, ASurfaceFacesWhereItWasSeenFrom) {
  PhScene3d scene;
  auto source = std::make_shared<SurfaceSource>();
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Map"));
  auto sensor = std::make_shared<PhSensorComponent3d>();
  sensor->setDevice(std::shared_ptr<PhSensorSourceResource>(source));
  node->addComponent(sensor);
  sensor->loadNode();
  sensor->updateNodeContent();

  PhSceneCaptureRequest request;
  request.position = PhVector3f(0.0f, 0.0f, -0.5f);
  request.target = PhVector3f(0.0f, 0.0f, 2.0f);
  request.fieldOfView = 60.0f;
  request.size = 160;
  auto result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  if (const char *dir = std::getenv("PH_SENSOR_SNAPSHOT_DIR"))
    PhWriteImage((std::filesystem::path(dir) / "surface_front.png").string(),
                 *result.image);
  const PhImage &seen = *result.image;
  const auto at = [](const PhImage &image, int x, int y) {
    return image.data() + (y * image.width() + x) * 4;
  };
  // Every pixel of the middle, where the wall is, is the wall: no holes.
  const int cx = seen.width() / 2, cy = seen.height() / 2;
  int reddish = 0, middle = 0;
  for (int y = cy - 20; y < cy + 20; ++y)
    for (int x = cx - 20; x < cx + 20; ++x, ++middle) {
      const uint8_t *p = at(seen, x, y);
      reddish += p[0] > 60 && p[0] > p[1] + 30 && p[0] > p[2] + 30;
    }
  EXPECT_EQ(reddish, middle);
  // Kept, since the next picture takes the place of this one.
  const uint8_t *first = at(seen, cx, cy);
  const std::array<int, 3> front{first[0], first[1], first[2]};

  request.position = PhVector3f(0.0f, 0.0f, 4.5f);
  request.target = PhVector3f(0.0f, 0.0f, 0.0f);
  result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  if (const char *dir = std::getenv("PH_SENSOR_SNAPSHOT_DIR"))
    PhWriteImage((std::filesystem::path(dir) / "surface_back.png").string(),
                 *result.image);
  const uint8_t *back = at(*result.image, cx, cy);
  for (int channel = 0; channel < 3; ++channel)
    EXPECT_NEAR(back[channel], front[channel], 3) << channel;
  sensor->unloadNode();
}

// What it measured stands between a sun and a wall beyond: the wall is dark
// where the points or the surface are asked to stop light, and only then.
TEST_F(PhSensorRender, WhatItMeasuresCastsAShadowWhereAskedTo) {
  auto camera = std::make_shared<WallCamera>();
  camera->publish();
  for (const std::shared_ptr<PhSensorSourceResource> &source :
       {std::shared_ptr<PhSensorSourceResource>(camera),
        std::shared_ptr<PhSensorSourceResource>(
            std::make_shared<SurfaceSource>())}) {
    SCOPED_TRACE(source == camera ? "points" : "surface");
    PhScene3d scene;
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto sensor = std::make_shared<PhSensorComponent3d>();
    sensor->setDevice(source);
    sensor->setStride(1);
    sensor->setSizeUnit(PhPointSizeUnit::Metres);
    sensor->setPointSize(0.06f);
    scene.rootNode()->createChild("Sensor")->addComponent(sensor);
    sensor->loadNode();
    sensor->updateNodeContent();

    auto *wall = scene.rootNode()->createChild("Wall");
    wall->transform().setPosition({0.0f, 0.0f, 3.0f});
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 2.0f, 0.1f))));
    wall->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::make_shared<PhPbrMaterial3dResource>());
    wall->addComponent(renderer);
    auto *sun = scene.rootNode()->createChild("Sun");
    sun->transform().setPosition({0.0f, 0.0f, -1.0f});
    sun->transform().lookAt(PhVector3f(0.0f, 0.0f, 3.0f));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setCastShadows(true);
    sun->addComponent(light);

    // From between them.
    const auto brightness = [&] {
      PhSceneCaptureRequest request;
      request.position = PhVector3f(0.0f, 0.0f, 2.2f);
      request.target = PhVector3f(0.0f, 0.0f, 3.0f);
      request.fieldOfView = 60.0f;
      request.size = 64;
      const auto result = PhSceneCapture::capture(scene, request, {});
      EXPECT_TRUE(result.image) << result.error;
      if (!result.image)
        return -1;
      const PhImage &image = *result.image;
      return int(
          image
              .data()[(image.height() / 2 * image.width() + image.width() / 2) *
                          4 +
                      1]);
    };
    const int lit = brightness();
    EXPECT_GT(lit, 60);
    EXPECT_EQ(sensor->depthSignature(), 0u);
    sensor->setCastShadows(true);
    EXPECT_LT(brightness(), lit / 3);
    sensor->setShowPoints(false);
    EXPECT_NEAR(brightness(), lit, 2);
    sensor->unloadNode();
  }
}

namespace {

// One thing, a metre wide and tall and half a metre deep, standing on y =
// -0.5 two metres ahead.
class ObjectsSource final : public PhSensorSourceResource {
public:
  ObjectsSource() {
    objects->setToDevice(phSensorOpticalToScene());
    setSensors({objects});
    PhObjectFrame frame;
    PhTrackedObject thing;
    thing.id = 1;
    thing.label = "chair";
    thing.position = PhVector3f(0.0f, -0.5f, 2.0f);
    thing.width = 1.0f;
    thing.height = 1.0f;
    thing.depth = 0.5f;
    frame.objects.push_back(thing);
    objects->publish(std::move(frame));
  }
  std::shared_ptr<PhObjectSensor> objects =
      std::make_shared<PhObjectSensor>("Objects");
};

} // namespace

// An object is drawn as its box's edges: the bars show, its middle is what
// is behind it.
TEST_F(PhSensorRender, AnObjectIsTheEdgesOfItsBox) {
  PhScene3d scene;
  auto source = std::make_shared<ObjectsSource>();
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Things"));
  auto sensor = std::make_shared<PhSensorComponent3d>();
  sensor->setDevice(std::shared_ptr<PhSensorSourceResource>(source));
  node->addComponent(sensor);
  sensor->loadNode();
  sensor->updateNodeContent();

  PhSceneCaptureRequest request;
  request.position = PhVector3f(0.0f, 0.0f, -0.5f);
  request.target = PhVector3f(0.0f, 0.0f, 2.0f);
  request.fieldOfView = 60.0f;
  request.size = 160;
  auto result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  if (const char *dir = std::getenv("PH_SENSOR_SNAPSHOT_DIR"))
    PhWriteImage((std::filesystem::path(dir) / "object_box.png").string(),
                 *result.image);
  const PhImage &seen = *result.image;
  const auto at = [&](int x, int y) {
    return seen.data() + (y * seen.width() + x) * 4;
  };
  const auto same = [](const uint8_t *a, const uint8_t *b) {
    return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) +
               std::abs(a[2] - b[2]) <
           12;
  };
  const int cx = seen.width() / 2, cy = seen.height() / 2;
  const uint8_t *corner = at(2, 2);
  // Hollow: the middle is the background.
  EXPECT_TRUE(same(at(cx, cy), corner));
  // Its upright edges half a metre either side of the middle, 2.25 and 2.75
  // m away: 60 degrees across the picture's height makes them 14 to 18
  // pixels out. The bars are bright; the background and its grid dark.
  const auto bright = [&](int x) {
    const uint8_t *p = at(x, cy);
    return p[0] + p[1] + p[2] > 200;
  };
  int barsLeft = 0, barsRight = 0;
  for (int x = cx - 24; x < cx - 8; ++x)
    barsLeft += bright(x);
  for (int x = cx + 8; x < cx + 24; ++x)
    barsRight += bright(x);
  EXPECT_GT(barsLeft, 0);
  EXPECT_GT(barsRight, 0);
  sensor->unloadNode();
}
