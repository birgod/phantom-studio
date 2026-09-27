#include "PhMujocoImporter.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dPreview.hpp>
#include <PhScene3dRenderer.hpp>
#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <gtest/gtest.h>
#include <memory>

namespace {

class PhantomMujocoRenderTest : public ::testing::Test {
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

bool PhantomMujocoRenderTest::_engineReady = false;

void expectSceneIsVisibleWithoutWashout(const std::filesystem::path &path,
                                        const PhVector3f &cameraPosition,
                                        const PhVector3f &target,
                                        const char *outputVariable) {
  PhScene3d scene;
  auto *imported = importMujocoScene(path.string());
  ASSERT_NE(imported, nullptr);
  scene.getRootNode()->addChild(imported);

  auto *cameraNode = scene.getRootNode()->createChild("Camera");
  cameraNode->transform().setPosition(cameraPosition);
  cameraNode->transform().lookAt(target);
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(52.0f, 16.0f / 9.0f, 0.1f, 100.0f);
  cameraNode->addComponent(camera);

  PhScene3dRenderer renderer;
  renderer.setSize(192, 108);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  ASSERT_TRUE(renderer.render(scene, *camera));
  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);

  size_t visible = 0;
  size_t white = 0;
  double luminance = 0.0;
  for (int y = 0; y < image->height(); ++y) {
    for (int x = 0; x < image->width(); ++x) {
      const PhColor pixel = image->getPixel(x, y);
      const float maximum = std::max({pixel.r, pixel.g, pixel.b});
      if (maximum <= 0.03f)
        continue;
      ++visible;
      luminance += 0.2126 * pixel.r + 0.7152 * pixel.g + 0.0722 * pixel.b;
      if (pixel.r > 0.98f && pixel.g > 0.98f && pixel.b > 0.98f)
        ++white;
    }
  }

  ASSERT_GT(visible, 1000u);
  EXPECT_LT(static_cast<double>(white) / visible, 0.35);
  EXPECT_LT(luminance / visible, 0.85);

  if (const char *output = std::getenv(outputVariable))
    EXPECT_TRUE(image->save(output));
}

} // namespace

TEST_F(PhantomMujocoRenderTest, CarouselLightsDoNotWashOutTheFrame) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "carousel.xml";
  expectSceneIsVisibleWithoutWashout(path, {6.0f, 4.5f, 9.0f},
                                     {0.0f, 0.4f, 2.8f},
                                     "PHANTOM_TEST_RENDER_OUTPUT");
}

TEST_F(PhantomMujocoRenderTest, TreadmillLightsDoNotWashOutTheFrame) {
  const auto path = std::filesystem::path(__FILE__).parent_path() / "data" /
                    "surfacevel" / "treadmill.xml";
  expectSceneIsVisibleWithoutWashout(path, {2.2f, 1.7f, 2.4f},
                                     {-0.1f, 0.7f, 0.0f},
                                     "PHANTOM_TEST_TREADMILL_RENDER_OUTPUT");
}

TEST_F(PhantomMujocoRenderTest, SliderCrankSitesAreVisible) {
  const auto path = std::filesystem::path(__FILE__).parent_path() / "data" /
                    "slider_crank.xml";
  expectSceneIsVisibleWithoutWashout(path, {0.45f, 0.35f, 0.75f},
                                     {0.0f, 0.0f, 0.0f},
                                     "PHANTOM_TEST_SLIDER_CRANK_RENDER_OUTPUT");
}

TEST_F(PhantomMujocoRenderTest, MugTextureAndLightingAreVisible) {
  std::filesystem::path path;
  if (const char *configured = std::getenv("MUJOCO_MODEL_DIR"))
    path = std::filesystem::path(configured) / "mug" / "mug.xml";
  if (path.empty() || !std::filesystem::exists(path))
    path = "/home/buresu/Desktop/mujoco-3.12.0/model/mug/mug.xml";
  if (!std::filesystem::exists(path))
    path = "/home/buresu/Documents/mujoco/model/mug/mug.xml";
  if (!std::filesystem::exists(path))
    GTEST_SKIP() << "MuJoCo mug sample is not available";
  expectSceneIsVisibleWithoutWashout(path, {0.25f, 0.18f, 0.25f},
                                     {0.0f, 0.04f, 0.0f},
                                     "PHANTOM_TEST_MUG_RENDER_OUTPUT");
}

// No 3D codec reads an MJCF and its container publishes only visuals, so the
// preview has to build the tree the way a drop does -- through the importer.
TEST_F(PhantomMujocoRenderTest, ThePreviewBuildsAnMjcfThroughItsImporter) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "carousel.xml";

  PhScene3dPreview preview;
  ASSERT_TRUE(preview.open(path.string()));
  auto image = preview.render(64);
  ASSERT_NE(image, nullptr);

  size_t visible = 0;
  for (int y = 0; y < image->height(); ++y)
    for (int x = 0; x < image->width(); ++x)
      if (image->getPixel(x, y).a > 0.0f)
        ++visible;
  EXPECT_GT(visible, 0u);

  if (const char *output = std::getenv("PHANTOM_TEST_PREVIEW_RENDER_OUTPUT"))
    EXPECT_TRUE(image->save(output));
}
