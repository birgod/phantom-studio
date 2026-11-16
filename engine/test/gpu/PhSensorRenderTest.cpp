#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <device/depthcamera/PhDepthCamera.hpp>
#include <resource/device/PhSensorSourceResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhSensorComponent3d.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneRuntime.hpp>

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
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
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

TEST_F(PhSensorRender, PointsLandInFrontOfTheNodeTheRightWayUp) {
  PhScene3d scene;
  auto device = std::make_shared<WallCamera>();
  device->publish();

  // The sensor at the origin, looking down its node's +z as a camera node
  // does.
  auto *node =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Sensor"));
  auto sensor = std::make_shared<PhSensorComponent3d>();
  sensor->setDevice(std::shared_ptr<PhSensorSourceResource>(device));
  sensor->setStride(1);
  sensor->setPointSize(8.0f);
  node->addComponent(sensor);
  sensor->load();
  sensor->updateContent();
  ASSERT_EQ(sensor->getPointCount(), 96u * 72u);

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
    image.save(
        (std::filesystem::path(dir) / "sensor_render.png").string().c_str());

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

  sensor->unload();
}
