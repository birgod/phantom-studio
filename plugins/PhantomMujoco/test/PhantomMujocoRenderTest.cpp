#include <PhEngine.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhImage.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dPreview.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include "PhMujocoImporter.hpp"
#include "PhMujocoTestModels.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <memory>

#include <gtest/gtest.h>

namespace {

class PhantomMujocoRenderTest : public ::testing::Test {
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

bool PhantomMujocoRenderTest::_engineReady = false;

void expectSceneIsVisibleWithoutWashout(const std::filesystem::path &path,
                                        const PhVector3f &cameraPosition,
                                        const PhVector3f &target,
                                        const char *outputVariable) {
  PhScene3d scene;
  auto imported = importMujocoScene(path.string());
  ASSERT_NE(imported, nullptr);
  scene.rootNode()->addChild(std::move(imported));

  auto *cameraNode = scene.rootNode()->createChild("Camera");
  cameraNode->transform().setPosition(cameraPosition);
  cameraNode->transform().lookAt(target);
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(52.0f, 0.1f, 100.0f);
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
    EXPECT_TRUE(PhWriteImage(output, *image));
}

} // namespace

TEST_F(PhantomMujocoRenderTest, CarouselLightsDoNotWashOutTheFrame) {
  const auto path =
      std::filesystem::path(phMujocoModel("surfacevel/carousel.xml"));
  expectSceneIsVisibleWithoutWashout(path, {6.0f, 4.5f, 9.0f},
                                     {0.0f, 0.4f, 2.8f},
                                     "PHANTOM_TEST_RENDER_OUTPUT");
}

TEST_F(PhantomMujocoRenderTest, TreadmillLightsDoNotWashOutTheFrame) {
  const auto path =
      std::filesystem::path(phMujocoModel("surfacevel/treadmill.xml"));
  expectSceneIsVisibleWithoutWashout(path, {2.2f, 1.7f, 2.4f},
                                     {-0.1f, 0.7f, 0.0f},
                                     "PHANTOM_TEST_TREADMILL_RENDER_OUTPUT");
}

TEST_F(PhantomMujocoRenderTest, SliderCrankSitesAreVisible) {
  const auto path =
      std::filesystem::path(phMujocoModel("slider_crank/slider_crank.xml"));
  expectSceneIsVisibleWithoutWashout(path, {0.45f, 0.35f, 0.75f},
                                     {0.0f, 0.0f, 0.0f},
                                     "PHANTOM_TEST_SLIDER_CRANK_RENDER_OUTPUT");
}

TEST_F(PhantomMujocoRenderTest, MugTextureAndLightingAreVisible) {
  expectSceneIsVisibleWithoutWashout(phMujocoModel("mug/mug.xml"),
                                     {0.25f, 0.18f, 0.25f}, {0.0f, 0.04f, 0.0f},
                                     "PHANTOM_TEST_MUG_RENDER_OUTPUT");
}

// No 3D codec reads an MJCF and its container publishes only visuals, so the
// preview has to build the tree the way a drop does -- through the importer.
TEST_F(PhantomMujocoRenderTest, ThePreviewBuildsAnMjcfThroughItsImporter) {
  const auto path =
      std::filesystem::path(phMujocoModel("surfacevel/carousel.xml"));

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
    EXPECT_TRUE(PhWriteImage(output, *image));
}
