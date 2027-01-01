#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhHalf.hpp>
#include <render/PhPostEffects.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/PhSceneShots3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhFurComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhWaterSurfaceComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A scene as another renderer gets it.
namespace {
class PhSceneShots3dTest : public ::testing::Test {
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
    auto *eye = scene.createNode("Eye");
    eye->transform().setPosition({1.0f, 2.0f, -5.0f});
    eye->transform().lookAt({0.0f, 0.5f, 0.0f});
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize / 2});
    camera->setPerspective(40.0f, 0.1f, 100.0f);
    camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    scene.setRuntimeCamera(camera.get());
  }

  template <typename Component> std::shared_ptr<Component> add(PhNode3d &node) {
    auto component = std::make_shared<Component>();
    node.addComponent(component);
    return component;
  }
  PhNode3d &addMesh(const char *name,
                    const std::shared_ptr<PhMaterial3dResource> &material) {
    auto *node = scene.createNode(name);
    add<PhMeshComponent3d>(*node)->setMesh(PhRef<PhMesh3dResource>(mesh));
    add<PhMeshRendererComponent3d>(*node)->setMaterials({material});
    return *node;
  }
  static std::shared_ptr<PhImageTextureResource> picture() {
    auto image = std::make_shared<PhImage>(4, 2, PhImage::Format::RGBA8);
    for (int y = 0; y < 2; ++y)
      for (int x = 0; x < 4; ++x)
        image->setPixel(x, y, PhColor(float(x) / 3.0f, float(y), 0.0f, 1.0f));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    return texture;
  }

  void draw() {
    scene.load();
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize / 2);
    ASSERT_TRUE(renderer.render(scene));
  }
  PhMatrix4f viewProjection() const {
    return camera->getViewProjectionMatrix(2.0f);
  }
  PhSceneShot take(const PhPostEffects &effects = {}) {
    return shots.take(scene, *camera, viewProjection(), kSize, kSize / 2,
                      effects);
  }

  static constexpr int kSize = 64;
  PhScene3d scene;
  PhSceneShots3d shots;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhRenderTextureResource> target =
      std::make_shared<PhRenderTextureResource>();
  std::shared_ptr<PhMesh3dResource> mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 16, 8));
};
bool PhSceneShots3dTest::_engineReady = false;
} // namespace

TEST_F(PhSceneShots3dTest, TheCameraShowsWhatItsMatrixDoes) {
  const auto same = [&] {
    const PhSceneShot::Camera at = take().camera;
    const Eigen::Matrix4f matrix = viewProjection().toEigen();
    for (const PhVector3f place :
         {PhVector3f(0.0f, 0.0f, 0.0f), PhVector3f(1.0f, 1.0f, 2.0f),
          PhVector3f(-2.0f, 0.3f, 1.0f)}) {
      const Eigen::Vector4f seen = matrix * place.toEigen().homogeneous();
      const Eigen::Vector3f off = place.toEigen() - at.position.toEigen();
      const float depth =
          at.isOrthographic ? 1.0f : off.dot(at.ahead.toEigen());
      const float x = off.dot(at.right.toEigen()) / depth;
      const float y = off.dot(at.up.toEigen()) / depth;
      EXPECT_NEAR(seen.x() / seen.w(),
                  (x - at.left) / (at.rightSide - at.left) * 2.0f - 1.0f,
                  1e-3f);
      EXPECT_NEAR(seen.y() / seen.w(),
                  (y - at.bottom) / (at.top - at.bottom) * 2.0f - 1.0f, 1e-3f);
    }
    // The engine's axes.
    EXPECT_NEAR(
        (at.up.toEigen().cross(at.ahead.toEigen()) - at.right.toEigen()).norm(),
        0.0f, 1e-4f);
  };
  same();
  camera->setLensShift({0.2f, -0.1f});
  same();
  camera->setLensShift({0.0f, 0.0f});
  camera->setOrthographic(-2.0f, 3.0f, -1.0f, 2.0f, 0.1f, 100.0f);
  same();
  EXPECT_TRUE(take().camera.isOrthographic);
}

TEST_F(PhSceneShots3dTest, ThingsHaveTheirPlacesSurfacesAndLayers) {
  auto paint = std::make_shared<PhPbrMaterial3dResource>();
  paint->setBaseColor({0.2f, 0.4f, 0.6f, 1.0f});
  paint->setSpecularRoughness(0.25f);
  paint->setThinFilmThickness(0.6f);
  paint->setThinFilmWeight(1.0f);
  paint->setBaseColorMap(PhRef<PhTextureResource>(picture()));
  PhNode3d &one = addMesh("One", paint);
  one.transform().setPosition({1.0f, 2.0f, 3.0f});
  addMesh("Two", paint);
  auto glow = std::make_shared<PhUnlitMaterial3dResource>();
  glow->setBaseColor({0.5f, 1.0f, 0.0f, 1.0f});
  addMesh("Sign", glow);
  PhNode3d &hidden = addMesh("Hidden", paint);
  hidden.setActive(false);
  add<PhFogComponent3d>(*scene.createNode("Haze"));
  draw();

  const PhSceneShot shot = take();
  ASSERT_EQ(shot.things.size(), 3u);
  EXPECT_EQ(shot.things[0].name, "One");
  EXPECT_EQ(shot.things[0].mesh, mesh->mesh());
  ASSERT_EQ(shot.things[0].places.size(), 1u);
  EXPECT_NEAR(shot.things[0].places[0].toWorld(1, 3), 2.0f, 1e-5f);
  // One material is one surface.
  ASSERT_EQ(shot.surfaces.size(), 2u);
  EXPECT_EQ(shot.things[0].surfaces, shot.things[1].surfaces);
  const PhSceneShot::Surface &surface = shot.surfaces[0];
  EXPECT_FLOAT_EQ(surface.baseColor.g, 0.4f);
  EXPECT_FLOAT_EQ(surface.specularRoughness, 0.25f);
  EXPECT_FLOAT_EQ(surface.thinFilmThickness, 0.6f);
  const PhSceneShot::Map &map = surface.map(PhPbrMap::BaseColor);
  ASSERT_TRUE(map);
  ASSERT_EQ(map.picture->width, 4);
  ASSERT_EQ(map.picture->height, 2);
  EXPECT_FALSE(map.picture->isLight);
  EXPECT_EQ(map.picture->pixels[3 * 4], 255);
  EXPECT_EQ(map.picture->pixels[3 * 4 + 1], 0);
  EXPECT_EQ(map.picture->pixels[4 * 4 + 1], 255); // the second row
  // What glows is as it is on a display.
  EXPECT_EQ(shot.surfaces[1].kind, PhSceneShot::Surface::Kind::Glowing);
  EXPECT_NEAR(shot.surfaces[1].emission.r, std::pow(0.5f, 2.2f), 1e-4f);
  EXPECT_EQ(shot.leftOut, (std::map<std::string, int>{{"fog", 1}}));
  // The same picture in the next.
  EXPECT_EQ(take().surfaces[0].map(PhPbrMap::BaseColor).picture, map.picture);
}

TEST_F(PhSceneShots3dTest, LightIsAsTheCameraTakesItIn) {
  auto sun = add<PhLightComponent3d>(*scene.createNode("Sun"));
  sun->setLightType(PhLightComponent3d::LightType::Directional);
  sun->setIntensity(2.0f);
  auto sky = add<PhEnvironmentComponent3d>(*scene.createNode("Sky"));
  sky->setTexture(PhRef<PhTextureResource>(picture()));
  sky->setTint({1.0f, 0.5f, 0.25f, 1.0f});
  sky->setIntensity(3.0f);
  sky->setRotation(90.0f);
  sky->setLightingIntensity(0.5f);
  draw();
  const PhSceneShot shot = take();
  ASSERT_EQ(shot.lights.size(), 1u);
  EXPECT_FLOAT_EQ(shot.lights[0].light.intensity, 2.0f);
  EXPECT_TRUE(shot.sky.picture);
  EXPECT_NEAR(shot.sky.color.g, 1.5f, 1e-5f);
  EXPECT_NEAR(shot.sky.turned, 1.5708f, 1e-3f);
  EXPECT_FLOAT_EQ(shot.sky.lights, 0.5f);
  EXPECT_TRUE(shot.sky.isSeen);
}

TEST_F(PhSceneShots3dTest, TheLensIsTheOneItIsBlurredWith) {
  draw();
  EXPECT_EQ(take().camera.apertureRadius, 0.0f);
  PhPostEffects effects;
  PhDepthOfFieldSettings lens;
  lens.distance = 3.0f;
  lens.aperture = 2.0f;
  lens.sensorHeight = 24.0f;
  lens.useLens = false;
  effects.depthOfField = lens;
  const PhSceneShot::Camera at = take(effects).camera;
  EXPECT_FLOAT_EQ(at.focus, 3.0f);
  const float focal = 0.012f / std::tan(20.0f * 3.14159265f / 180.0f);
  EXPECT_NEAR(at.apertureRadius, focal / 4.0f, 1e-5f);
}

TEST_F(PhSceneShots3dTest, FurAndWaterAreReadBack) {
  PhNode3d &ball = addMesh("Ball", std::make_shared<PhPbrMaterial3dResource>());
  auto fur = add<PhFurComponent3d>(ball);
  fur->setWidth(0.01f);
  auto water = add<PhWaterSurfaceComponent3d>(*scene.createNode("Pond"));
  // Until it has grown.
  for (int i = 0; i < 200 && fur->fur().readPoints().empty(); ++i) {
    scene.advanceContent(double(i) / 60.0);
    draw();
  }
  const PhSceneShot shot = take();
  ASSERT_EQ(shot.strands.size(), 1u);
  const PhSceneShot::Strands &strands = shot.strands[0];
  EXPECT_GT(strands.colors.size(), 100u);
  ASSERT_EQ(strands.points.size(),
            strands.colors.size() * strands.pointsOfEach);
  EXPECT_NEAR(strands.points[0].w(), 0.01f, 1e-5f);
  // Its roots are on the ball.
  EXPECT_NEAR(strands.points[0].toEigen().head<3>().norm(), 0.5f, 0.02f);
  ASSERT_EQ(shot.things.size(), 2u);
  const auto &pond = shot.things[1];
  const auto &face = shot.surfaces[size_t(pond.surfaces[0])];
  EXPECT_TRUE(face.isWater);
  // Three sizes of waves, of which each goes both up and down.
  ASSERT_EQ(face.slopes.size(), 3u);
  EXPECT_NEAR(face.slopes[0].lies.scale.x(),
              1.0f / water->playback().waves().sides()[0], 1e-5f);
  for (const auto &slope : face.slopes) {
    ASSERT_TRUE(slope.picture->isLight);
    float least = 0.0f, most = 0.0f;
    for (size_t at = 0; at < slope.picture->pixels.size(); at += 8) {
      uint16_t half = 0;
      std::memcpy(&half, slope.picture->pixels.data() + at, sizeof(half));
      least = std::min(least, phHalfToFloat(half));
      most = std::max(most, phHalfToFloat(half));
    }
    EXPECT_LT(least, -0.01f);
    EXPECT_GT(most, 0.01f);
  }
  ASSERT_GT(pond.mesh->indexCount(), 0u);
  // Clockwise from above, where the light is.
  const auto vertices = pond.mesh->vertices();
  const auto *index =
      reinterpret_cast<const uint32_t *>(pond.mesh->indexData().data());
  const Eigen::Vector3f a = vertices[index[0]].position.toEigen();
  const Eigen::Vector3f b = vertices[index[1]].position.toEigen();
  const Eigen::Vector3f c = vertices[index[2]].position.toEigen();
  EXPECT_GT((b - a).cross(c - a).y(), 0.0f);
}
