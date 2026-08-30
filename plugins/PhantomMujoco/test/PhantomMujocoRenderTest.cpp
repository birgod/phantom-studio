#include "PhMujocoImporter.hpp"
#include <PhCameraComponent3d.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhNode3d.hpp>
#include <PhScene3d.hpp>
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

} // namespace

TEST_F(PhantomMujocoRenderTest, CarouselLightsDoNotWashOutTheFrame) {
  const auto path =
      std::filesystem::path(__FILE__).parent_path() / "data" / "carousel.xml";
  PhScene3d scene;
  auto *imported = importMujocoScene(path.string());
  ASSERT_NE(imported, nullptr);
  scene.getRootNode()->addChild(imported);

  auto *cameraNode = scene.getRootNode()->createChild("Camera");
  cameraNode->transform().setPosition({6.0f, 4.5f, 9.0f});
  cameraNode->transform().lookAt({0.0f, 0.4f, 2.8f});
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

  if (const char *output = std::getenv("PHANTOM_TEST_RENDER_OUTPUT"))
    EXPECT_TRUE(image->save(output));
}
