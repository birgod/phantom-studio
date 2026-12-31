#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <functional>
#include <memory>
#include <numbers>

#include <gtest/gtest.h>

// The unit tests pin light collection and uniform packing. These render a lit
// plane on the GPU and read the pixel back, so what is pinned is that a light
// placed in the scene actually reaches the shader and changes what is drawn --
// the half of the path no CPU-side assertion can reach.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhLightingRender : public ::testing::Test {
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

bool PhLightingRender::_engineReady = false;

// A white plane in the XZ ground plane, viewed from above. Nothing lights it
// until a test adds a light, so every pixel difference is the light's doing.
struct LitSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> plane;
  std::shared_ptr<PhPbrMaterial3dResource> material;

  LitSceneFixture() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f));
    material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setBaseMetalness(0.0f);
    material->setSpecularRoughness(1.0f);

    auto *planeNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Plane"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(plane));
    planeNode->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    planeNode->addComponent(std::move(renderer));

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  // A light pointing straight down at the plane.
  PhLightComponent3d *addLight(PhLightComponent3d::LightType type,
                               const PhColor &color, float intensity) {
    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    node->transform().setPosition({0.0f, 4.0f, 0.0f});
    // lookAt aims the node's forward axis, which is the direction the light
    // travels -- straight down onto the plane.
    node->transform().lookAt(PhVector3f::Zero());

    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(type);
    light->setColor(color);
    light->setIntensity(intensity);
    light->setRange(20.0f);
    node->addComponent(light);
    return light.get();
  }
};

// Center pixel of a render, or nullopt when the GPU is unavailable.
bool renderCenter(PhScene3d &scene, PhColor &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(32, 32);
  return true;
}

} // namespace

// A scene with no light of its own is still lit, by the viewport headlight --
// an unlit scene must not read back as black.
TEST_F(PhLightingRender, SceneWithNoLightsFallsBackToHeadlight) {
  LitSceneFixture fixture;

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.r, 0.2f);
  EXPECT_GT(center.g, 0.2f);
  EXPECT_GT(center.b, 0.2f);
}

// The light's colour reaches the surface: a red light on a white plane reads
// back red, which the fixed white light this replaced could never produce.
TEST_F(PhLightingRender, DirectionalLightColorsTheSurface) {
  LitSceneFixture fixture;
  fixture.addLight(PhLightComponent3d::LightType::Directional,
                   PhColor(1.0f, 0.0f, 0.0f, 1.0f), 3.0f);

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.r, 0.5f);
  EXPECT_LT(center.g, 0.2f);
  EXPECT_LT(center.b, 0.2f);
}

// Intensity is a radiance multiplier, so more of it is brighter.
TEST_F(PhLightingRender, IntensityScalesBrightness) {
  PhColor dim;
  {
    LitSceneFixture fixture;
    fixture.addLight(PhLightComponent3d::LightType::Directional, PhColor::White,
                     0.4f);
    if (!renderCenter(fixture.scene, dim))
      GTEST_SKIP() << "offscreen render unavailable";
  }

  PhColor bright;
  {
    LitSceneFixture fixture;
    fixture.addLight(PhLightComponent3d::LightType::Directional, PhColor::White,
                     4.0f);
    ASSERT_TRUE(renderCenter(fixture.scene, bright));
  }

  EXPECT_GT(bright.r, dim.r + 0.1f);
}

// Two lights add. Red plus green on a white plane reads back yellow-ish, which
// a single-light shader cannot produce however it is configured.
TEST_F(PhLightingRender, LightsAccumulate) {
  LitSceneFixture fixture;
  fixture.addLight(PhLightComponent3d::LightType::Directional,
                   PhColor(1.0f, 0.0f, 0.0f, 1.0f), 3.0f);
  fixture.addLight(PhLightComponent3d::LightType::Directional,
                   PhColor(0.0f, 1.0f, 0.0f, 1.0f), 3.0f);

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.r, 0.5f);
  EXPECT_GT(center.g, 0.5f);
  EXPECT_LT(center.b, 0.2f);
}

// A disabled light stops lighting: the scene falls back to the headlight, which
// is white, so the red tint disappears.
TEST_F(PhLightingRender, DisablingALightRemovesItsContribution) {
  LitSceneFixture fixture;
  auto *light = fixture.addLight(PhLightComponent3d::LightType::Directional,
                                 PhColor(1.0f, 0.0f, 0.0f, 1.0f), 3.0f);

  PhColor lit;
  if (!renderCenter(fixture.scene, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_LT(lit.g, 0.2f);

  light->setEnabled(false);
  PhColor unlit;
  ASSERT_TRUE(renderCenter(fixture.scene, unlit));
  EXPECT_GT(unlit.g, 0.2f);
}

// A light faded to nothing leaves the dark, not the headlight.
TEST_F(PhLightingRender, ALightTurnedDownToNothingLeavesTheDark) {
  LitSceneFixture fixture;
  auto *light = fixture.addLight(PhLightComponent3d::LightType::Directional,
                                 PhColor::White, 0.0f);
  fixture.scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(center.g, 0.01f);

  light->setEnabled(false);
  ASSERT_TRUE(renderCenter(fixture.scene, center));
  EXPECT_GT(center.g, 0.2f) << "a disabled one is not there";
}

// Scene ambient reaches the shader. It replaced a constant baked into the
// fragment source, so changing it must change the render.
TEST_F(PhLightingRender, AmbientLightsUnlitFacing) {
  LitSceneFixture fixture;
  // A light pointing away from the plane contributes nothing, leaving ambient
  // as the only term -- and keeps the headlight fallback out of the picture.
  auto *node = fixture.scene.rootNode()->addChild(
      std::make_unique<PhNode3d>("AwayLight"));
  node->transform().setPosition({0.0f, 4.0f, 0.0f});
  node->transform().lookAt(PhVector3f(0.0f, 40.0f, 0.0f));
  auto away = std::make_shared<PhLightComponent3d>();
  away->setLightType(PhLightComponent3d::LightType::Directional);
  node->addComponent(away);

  fixture.scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.6f, 1.0f));

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.b, 0.3f);
  EXPECT_LT(center.r, 0.2f);
}

// ── Directional lights have no position ──────────────────────────────────────

// A directional light models a source infinitely far away -- the sun -- so only
// its orientation carries meaning. Moving one changes nothing, which surprises
// people often enough to be worth pinning: it is the model working, not a
// transform being ignored by mistake.
TEST_F(PhLightingRender, DirectionalLightIgnoresItsPosition) {
  LitSceneFixture fixture;
  auto *light = fixture.addLight(PhLightComponent3d::LightType::Directional,
                                 PhColor::White, 2.0f);
  auto *node = light->node();
  ASSERT_NE(node, nullptr);

  PhColor before;
  if (!renderCenter(fixture.scene, before))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(before.r, 0.1f) << "the plane is not lit to begin with";

  // Somewhere else entirely, still pointing the same way.
  node->transform().setPosition({250.0f, 900.0f, -430.0f});
  node->transform().lookAt(node->transform().position() +
                           PhVector3f(0.0f, -1.0f, 0.0f));

  PhColor after;
  ASSERT_TRUE(renderCenter(fixture.scene, after));
  EXPECT_NEAR(before.r, after.r, 0.01f);
  EXPECT_NEAR(before.g, after.g, 0.01f);
  EXPECT_NEAR(before.b, after.b, 0.01f);
}

// Rotation is the half that does matter, so turning one away darkens the plane.
// Without this the test above would also pass if directional lights did nothing
// at all.
TEST_F(PhLightingRender, DirectionalLightFollowsItsRotation) {
  LitSceneFixture fixture;
  auto *light = fixture.addLight(PhLightComponent3d::LightType::Directional,
                                 PhColor::White, 2.0f);
  auto *node = light->node();
  ASSERT_NE(node, nullptr);

  PhColor facingDown;
  if (!renderCenter(fixture.scene, facingDown))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(facingDown.r, 0.1f);

  // Point it up instead: the plane faces +Y, so nothing reaches it.
  node->transform().lookAt(PhVector3f(0.0f, 40.0f, 0.0f));

  PhColor facingUp;
  ASSERT_TRUE(renderCenter(fixture.scene, facingUp));
  EXPECT_LT(facingUp.r, facingDown.r * 0.5f);
}

// The shadow a directional light casts is fitted to what the scene contains,
// not to where the light node sits, so moving it must not move the shadow
// either -- the two halves have to agree about the model.
TEST_F(PhLightingRender, DirectionalShadowIgnoresLightPosition) {
  LitSceneFixture fixture;
  auto *light = fixture.addLight(PhLightComponent3d::LightType::Directional,
                                 PhColor::White, 2.0f);
  light->setCastShadows(true);

  // A blocker between the light and the plane.
  auto blocker = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f));
  auto blockerMaterial = std::make_shared<PhPbrMaterial3dResource>();
  auto *blockerNode =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Blocker"));
  blockerNode->transform().setPosition({0.0f, 2.0f, 0.0f});
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(blocker));
  blockerNode->addComponent(std::move(meshComp));
  auto blockerRenderer = std::make_shared<PhMeshRendererComponent3d>();
  blockerRenderer->setMaterialAt(0, blockerMaterial);
  blockerNode->addComponent(std::move(blockerRenderer));

  PhColor before;
  if (!renderCenter(fixture.scene, before))
    GTEST_SKIP() << "offscreen render unavailable";

  auto *node = light->node();
  ASSERT_NE(node, nullptr);
  node->transform().setPosition({250.0f, 900.0f, -430.0f});
  node->transform().lookAt(node->transform().position() +
                           PhVector3f(0.0f, -1.0f, 0.0f));

  PhColor after;
  ASSERT_TRUE(renderCenter(fixture.scene, after));
  EXPECT_NEAR(before.r, after.r, 0.02f);
}

namespace {

using Type = PhLightComponent3d::LightType;
using LightUnit = PhLightComponent3d::LightUnit;

// What the plane is like under a lamp four metres above it.
bool renderLit(Type type, float intensity, LightUnit unit, PhColor &out,
               const std::function<void(LitSceneFixture &)> &change = {}) {
  LitSceneFixture fixture;
  fixture.addLight(type, PhColor::White, intensity)->setUnit(unit);
  if (change)
    change(fixture);
  return renderCenter(fixture.scene, out);
}

PhCameraComponent3d &cameraOf(LitSceneFixture &fixture) {
  return *fixture.scene.runtimeCamera();
}

} // namespace

// In candela a lamp is as bright as one over the square of the distance says; a
// relative one is held back near by.
TEST_F(PhLightingRender, CandelaFallOffByTheSquareOfTheDistance) {
  PhColor strict, held, same;
  if (!renderLit(Type::Point, 8.0f, LightUnit::Candela, strict))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(
      renderLit(Type::Point, 8.0f * 17.0f / 16.0f, LightUnit::Relative, same));
  EXPECT_NEAR(strict.r, same.r, 0.006f);
  EXPECT_GT(strict.r, 0.1f);
  EXPECT_LT(strict.r, 0.9f);

  // As many lux are a metre off, and all round 4 pi as many lumens.
  PhColor other;
  ASSERT_TRUE(renderLit(Type::Point, 8.0f, LightUnit::Lux, other));
  EXPECT_NEAR(other.r, strict.r, 0.006f);
  ASSERT_TRUE(renderLit(Type::Point, 8.0f * 4.0f * std::numbers::pi_v<float>,
                        LightUnit::Lumen, other));
  EXPECT_NEAR(other.r, strict.r, 0.006f);

  // Near by the two are far apart.
  const auto lower = [](LitSceneFixture &fixture) {
    fixture.scene.rootNode()->findByPath("Light")->transform().setPosition(
        {0.0f, 0.5f, 0.0f});
  };
  ASSERT_TRUE(renderLit(Type::Point, 0.25f, LightUnit::Candela, strict, lower));
  ASSERT_TRUE(renderLit(Type::Point, 0.25f, LightUnit::Relative, held, lower));
  EXPECT_GT(strict.r, held.r + 0.1f);
}

// A camera set for the sun shows it as a relative light of a few times one, and
// one without an exposure shows more than white.
TEST_F(PhLightingRender, TheCameraExposesWhatHasAUnit) {
  constexpr float kSun = 100000.0f;
  const auto expose = [](LitSceneFixture &fixture) {
    cameraOf(fixture).setManualExposure(true);
  };
  PhCameraComponent3d camera;
  camera.setManualExposure(true);
  EXPECT_NEAR(camera.exposureValue(), 14.97f, 0.01f);

  PhColor sun, same;
  if (!renderLit(Type::Directional, kSun, LightUnit::Lux, sun, expose))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderLit(Type::Directional, kSun * camera.exposureScale(),
                        LightUnit::Relative, same));
  EXPECT_NEAR(sun.r, same.r, 0.006f);
  EXPECT_GT(sun.r, 0.3f);

  PhColor blown;
  ASSERT_TRUE(renderLit(Type::Directional, kSun, LightUnit::Lux, blown));
  EXPECT_GT(blown.r, 0.98f);

  // Two stops less light.
  PhColor closed, quarter;
  ASSERT_TRUE(renderLit(Type::Directional, kSun, LightUnit::Lux, closed,
                        [&](LitSceneFixture &fixture) {
                          expose(fixture);
                          cameraOf(fixture).setFNumber(32.0f);
                        }));
  ASSERT_TRUE(renderLit(Type::Directional, kSun * camera.exposureScale() / 4,
                        LightUnit::Relative, quarter));
  EXPECT_NEAR(closed.r, quarter.r, 0.006f);
}

// What is Relative stays as it is, whatever the camera is set to.
TEST_F(PhLightingRender, ExposureLeavesRelativeLightsAlone) {
  PhColor plain, exposed;
  if (!renderLit(Type::Spot, 20.0f, LightUnit::Relative, plain))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderLit(Type::Spot, 20.0f, LightUnit::Relative, exposed,
                        [](LitSceneFixture &fixture) {
                          cameraOf(fixture).setManualExposure(true);
                        }));
  EXPECT_EQ(plain.r, exposed.r);
}

// Whoever edits a scene sees it as its camera does, not by a camera of theirs.
TEST_F(PhLightingRender, TheEditorSeesByTheScenesExposure) {
  LitSceneFixture fixture;
  fixture.addLight(Type::Directional, PhColor::White, 100000.0f)
      ->setUnit(LightUnit::Lux);
  cameraOf(fixture).setManualExposure(true);
  PhColor scenes;
  if (!renderCenter(fixture.scene, scenes))
    GTEST_SKIP() << "offscreen render unavailable";

  auto *node =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Editor"));
  auto own = std::make_shared<PhCameraComponent3d>();
  own->setFlag(PhComponentFlag::EditorOnly);
  own->setPerspective(60.0f, 0.1f, 100.0f);
  node->addComponent(own);
  node->transform().setPosition({0.0f, 6.0f, 0.01f});
  node->transform().lookAt(PhVector3f::Zero());

  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  ASSERT_TRUE(renderer.renderEditor(fixture.scene, *own, {}));
  EXPECT_NEAR(renderer.image()->getPixel(20, 40).r, scenes.r, 0.02f);
}
