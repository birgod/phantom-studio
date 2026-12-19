#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <core/PhPointCloud.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/PhSceneCapture.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <numbers>

#include <gtest/gtest.h>

// How points are drawn, by the real renderer: their shape, a size in metres,
// and eye-dome lighting.
namespace {

class PhPointCloudRender : public ::testing::Test {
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
bool PhPointCloudRender::_engineReady = false;

constexpr int kSize = 256;
constexpr float kFieldOfView = 60.0f;

PhPointCloudRendererComponent3d &
addCloud(PhScene3d &scene, const std::vector<PhPointCloud::Point> &points) {
  auto resource = std::make_shared<PhPointCloudResource>();
  PhPointCloud cloud;
  cloud.setPoints(points);
  resource->setPointCloud(std::move(cloud));
  auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Cloud"));
  auto renderer = std::make_shared<PhPointCloudRendererComponent3d>();
  renderer->setPointCloud(resource);
  renderer->setColorMode(PhPointCloudColorMode::Constant);
  node->addComponent(renderer);
  return *renderer;
}

std::shared_ptr<PhImage> lookFrom(PhScene3d &scene, float distance,
                                  const char *snapshot) {
  PhSceneCaptureRequest request;
  request.position = PhVector3f(0.0f, 0.0f, -distance);
  request.target = PhVector3f(0.0f, 0.0f, 0.0f);
  request.fieldOfView = kFieldOfView;
  request.size = kSize;
  auto result = PhSceneCapture::capture(scene, request, {});
  EXPECT_TRUE(result.image) << result.error;
  if (result.image)
    if (const char *dir = std::getenv("PH_POINT_SNAPSHOT_DIR"))
      PhWriteImage((std::filesystem::path(dir) / snapshot).string(),
                   *result.image);
  return result.image;
}

int brightness(const PhImage &image, int x, int y) {
  const uint8_t *p = image.data() + (y * image.width() + x) * 4;
  return (p[0] + p[1] + p[2]) / 3;
}

// How many pixels of the middle row are lit.
int litAcross(const PhImage &image) {
  int lit = 0;
  for (int x = 0; x < image.width(); ++x)
    lit += brightness(image, x, image.height() / 2) > 64;
  return lit;
}

} // namespace

TEST_F(PhPointCloudRender, ARoundPointLeavesItsSquaresCornersEmpty) {
  PhScene3d scene;
  auto &cloud = addCloud(scene, {{PhVector3f(0, 0, 0), PhColor::White, 0}});
  cloud.setPointSize(40.0f);

  cloud.setPointShape(PhPointShape::Square);
  auto square = lookFrom(scene, 2.0f, "point_square.png");
  cloud.setPointShape(PhPointShape::Round);
  auto round = lookFrom(scene, 2.0f, "point_round.png");
  ASSERT_TRUE(square && round);

  const int cx = square->width() / 2, cy = square->height() / 2;
  // 17 px along both axes is inside the square and 24 px from the middle,
  // outside the 20 px disc.
  EXPECT_GT(brightness(*square, cx + 17, cy + 17), 128);
  EXPECT_LT(brightness(*round, cx + 17, cy + 17), 32);
  EXPECT_GT(brightness(*round, cx, cy), 128);
  EXPECT_GT(brightness(*round, cx + 17, cy), 128);
}

TEST_F(PhPointCloudRender, ASizeInMetresShrinksWithDistance) {
  PhScene3d scene;
  auto &cloud = addCloud(scene, {{PhVector3f(0, 0, 0), PhColor::White, 0}});
  cloud.setSizeUnit(PhPointSizeUnit::Metres);
  cloud.setPointSize(0.2f);

  auto near = lookFrom(scene, 2.0f, "point_metres_near.png");
  auto far = lookFrom(scene, 4.0f, "point_metres_far.png");
  ASSERT_TRUE(near && far);
  // Pixels per metre at a metre: half the height over tan(half the view).
  const float focal =
      near->height() * 0.5f /
      std::tan(kFieldOfView * 0.5f * std::numbers::pi_v<float> / 180.0f);
  EXPECT_NEAR(litAcross(*near), 0.2f * focal / 2.0f, 3.0f);
  EXPECT_NEAR(litAcross(*far), 0.2f * focal / 4.0f, 3.0f);
}

// A wall with a panel standing in front of its left half. Eye-dome lighting
// darkens the wall along the panel's edge, where the panel is nearer, and
// leaves the open wall alone.
TEST_F(PhPointCloudRender, EyeDomeLightingDarkensTheFarSideOfAnEdge) {
  std::vector<PhPointCloud::Point> points;
  for (int i = -100; i <= 100; ++i)
    for (int j = -100; j <= 100; ++j) {
      const float x = i * 0.01f, y = j * 0.01f;
      points.push_back({PhVector3f(x, y, 0.0f), PhColor::White, 0});
      if (x < 0.0f)
        points.push_back({PhVector3f(x, y, -0.5f), PhColor::White, 0});
    }
  PhScene3d scene;
  auto &cloud = addCloud(scene, points);
  cloud.setSizeUnit(PhPointSizeUnit::Metres);
  cloud.setPointSize(0.02f);
  cloud.setEyeDomeRadius(2.0f);

  auto plain = lookFrom(scene, 2.0f, "edl_off.png");
  cloud.setEyeDome(2.0f);
  auto shaded = lookFrom(scene, 2.0f, "edl_on.png");
  ASSERT_TRUE(plain && shaded);

  const int cx = plain->width() / 2, cy = plain->height() / 2;
  // Just right of the panel's edge: the wall, beside something nearer. The
  // band is as wide as the radius, wherever the edge falls in its pixel.
  const auto darkest = [&](const PhImage &image) {
    int least = 255;
    for (int x = cx; x <= cx + 4; ++x)
      least = std::min(least, brightness(image, x, cy));
    return least;
  };
  EXPECT_LT(darkest(*shaded), darkest(*plain) - 80);
  // Open wall, well away from the edge.
  EXPECT_NEAR(brightness(*shaded, cx + 50, cy), brightness(*plain, cx + 50, cy),
              8);
  // The panel itself is nearer than all round it.
  EXPECT_NEAR(brightness(*shaded, cx - 30, cy), brightness(*plain, cx - 30, cy),
              8);
}

// A voxel drawn as a cube, seen from above and in front: its top is lit more
// than its front, so a grid of them reads as solid.
TEST_F(PhPointCloudRender, ACubeIsLitFromAbove) {
  PhScene3d scene;
  auto &cloud = addCloud(scene, {{PhVector3f(0, 0, 0), PhColor::White, 0}});
  cloud.setPointShape(PhPointShape::Cube);
  cloud.setPointSize(0.5f);

  PhSceneCaptureRequest request;
  request.position = PhVector3f(0.0f, 1.5f, -1.5f);
  request.target = PhVector3f(0.0f, 0.0f, 0.0f);
  request.fieldOfView = kFieldOfView;
  request.size = kSize;
  auto result = PhSceneCapture::capture(scene, request, {});
  ASSERT_TRUE(result.image) << result.error;
  const PhImage &image = *result.image;
  if (const char *dir = std::getenv("PH_POINT_SNAPSHOT_DIR"))
    PhWriteImage((std::filesystem::path(dir) / "cube.png").string(), image);

  const int cx = image.width() / 2, cy = image.height() / 2;
  const int top = brightness(image, cx, cy - 12);
  const int front = brightness(image, cx, cy + 12);
  EXPECT_GT(front, 64) << "the front face is drawn";
  EXPECT_GT(top, front + 20);
  EXPECT_LT(brightness(image, cx + 70, cy), 32) << "nothing beside it";
}
