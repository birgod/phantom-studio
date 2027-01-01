#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhShadingMode.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <memory>

#include <gtest/gtest.h>

// A viewport can shade its geometry four ways. The mode is a separate axis
// from PhScene3dRenderMode -- that one decides whether editor-only things are
// drawn, this one decides what the surfaces look like.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhShadingModeRender : public ::testing::Test {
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

bool PhShadingModeRender::_engineReady = false;

// A plane facing the camera, lit head-on, filling the middle of the frame.
struct ShadingSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> plane;
  PhMeshRendererComponent3d *renderer = nullptr;
  std::shared_ptr<PhLightComponent3d> light;

  ShadingSceneFixture() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(6.0f, 6.0f));
    auto *planeNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Plane"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(plane));
    planeNode->addComponent(std::move(meshComp));
    auto meshRenderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer = meshRenderer.get();
    planeNode->addComponent(std::move(meshRenderer));

    auto *lightNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    lightNode->transform().setPosition({0.0f, 4.0f, 0.0f});
    lightNode->transform().lookAt(PhVector3f::Zero());
    light = std::make_shared<PhLightComponent3d>();
    light->setIntensity(2.0f);
    lightNode->addComponent(light);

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

  void use(std::shared_ptr<PhMaterial3dResource> material) {
    renderer->setMaterialAt(0, std::move(material));
  }
};

// Renders at `mode` and reports the fraction of the frame that is not the clear
// colour. Wireframe covers far less of it than a filled surface, which is the
// one thing that distinguishes them without knowing the exact shading.
bool coveredFraction(PhScene3d &scene, PhShadingMode mode, float &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.setShadingMode(mode);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;

  int covered = 0;
  for (int y = 0; y < image->height(); ++y)
    for (int x = 0; x < image->width(); ++x)
      if (image->getPixel(x, y).r + image->getPixel(x, y).g +
              image->getPixel(x, y).b >
          0.05f)
        ++covered;
  out = static_cast<float>(covered) /
        static_cast<float>(image->width() * image->height());
  return true;
}

bool renderCenter(PhScene3d &scene, PhShadingMode mode, PhColor &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.setShadingMode(mode);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(32, 32);
  return true;
}

} // namespace

// ── Wireframe ────────────────────────────────────────────────────────────────

// Edges only: a filled plane covers the frame, its wireframe covers a fraction
// of it.
TEST_F(PhShadingModeRender, WireframeDrawsEdgesInsteadOfSurfaces) {
  ShadingSceneFixture fixture;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  fixture.use(material);

  float full = 0.0f;
  if (!coveredFraction(fixture.scene, PhShadingMode::Full, full))
    GTEST_SKIP() << "offscreen render unavailable";
  float wire = 0.0f;
  ASSERT_TRUE(coveredFraction(fixture.scene, PhShadingMode::Wireframe, wire));

  EXPECT_GT(full, 0.5f) << "the filled plane should cover most of the frame";
  EXPECT_LT(wire, full * 0.5f) << "the wireframe should cover far less";
  EXPECT_GT(wire, 0.0f) << "but it must draw something";
}

// Every material draws the same colour in wireframe. The view exists to read
// topology, and tinting each surface by its own colour buries the edges.
TEST_F(PhShadingModeRender, WireframeIgnoresMaterialColour) {
  auto sample = [](const PhColor &base, PhColor &out) {
    ShadingSceneFixture fixture;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(base);
    fixture.use(material);
    // Sample an edge of the plane rather than its middle, which is empty.
    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    renderer.setClearColor(kClearColor);
    renderer.setShadingMode(PhShadingMode::Wireframe);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(fixture.scene))
      return false;
    const PhImage *image = renderer.image();
    if (!image)
      return false;
    // Brightest pixel: whichever edge the view caught.
    PhColor brightest = PhColor(0.0f, 0.0f, 0.0f, 1.0f);
    for (int y = 0; y < image->height(); ++y)
      for (int x = 0; x < image->width(); ++x) {
        const PhColor p = image->getPixel(x, y);
        if (p.r + p.g + p.b > brightest.r + brightest.g + brightest.b)
          brightest = p;
      }
    out = brightest;
    return true;
  };

  PhColor fromRed;
  if (!sample(PhColor(1.0f, 0.0f, 0.0f, 1.0f), fromRed))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor fromBlue;
  ASSERT_TRUE(sample(PhColor(0.0f, 0.0f, 1.0f, 1.0f), fromBlue));

  ASSERT_GT(fromRed.r + fromRed.g + fromRed.b, 0.1f) << "nothing was drawn";
  EXPECT_NEAR(fromRed.r, fromBlue.r, 0.02f);
  EXPECT_NEAR(fromRed.g, fromBlue.g, 0.02f);
  EXPECT_NEAR(fromRed.b, fromBlue.b, 0.02f);
}

// ── Simple ───────────────────────────────────────────────────────────────────

// PBR draws through the Lit model in the simple view: still lit, still its own
// base colour, but a different shading model -- so the pixel differs from full
// quality while staying recognisably the same surface.
TEST_F(PhShadingModeRender, SimpleDrawsPbrThroughTheLitModel) {
  ShadingSceneFixture fixture;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.8f, 0.2f, 0.2f, 1.0f));
  material->setSpecularRoughness(0.35f);
  material->setBaseMetalness(0.0f);
  // The light, the surface and the camera are on one axis here, so the
  // highlight lands on the sampled pixel and is white in both models. Turning
  // the specular lobe off is what leaves the base colour readable; the
  // highlight itself has its own test above.
  material->setSpecularWeight(0.0f);
  fixture.use(material);

  PhColor full;
  if (!renderCenter(fixture.scene, PhShadingMode::Full, full))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor simple;
  ASSERT_TRUE(renderCenter(fixture.scene, PhShadingMode::Simple, simple));

  // Lit, and still red.
  EXPECT_GT(simple.r, 0.2f);
  EXPECT_GT(simple.r, simple.g + 0.1f);
  EXPECT_GT(simple.r, simple.b + 0.1f);
  // A different model, so not the same pixel.
  EXPECT_GT(std::abs(simple.r - full.r) + std::abs(simple.g - full.g) +
                std::abs(simple.b - full.b),
            0.01f);
}

// An unlit one has no light to be without.
TEST_F(PhShadingModeRender, SimpleLeavesUnlitUnchanged) {
  ShadingSceneFixture fixture;
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.3f, 0.4f, 0.9f, 1.0f));
  fixture.use(material);

  PhColor full;
  if (!renderCenter(fixture.scene, PhShadingMode::Full, full))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor simple;
  ASSERT_TRUE(renderCenter(fixture.scene, PhShadingMode::Simple, simple));
  EXPECT_NEAR(full.r, simple.r, 0.01f);
  EXPECT_NEAR(full.g, simple.g, 0.01f);
  EXPECT_NEAR(full.b, simple.b, 0.01f);
}

// Whatever the scene is lit by, or not at all, what is not Full looks the same.
TEST_F(PhShadingModeRender, OnlyFullGoesByTheLightOfTheScene) {
  const auto seen = [](PhShadingMode mode, float intensity, PhColor &out) {
    ShadingSceneFixture fixture;
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setBaseColor(PhColor(0.2f, 0.7f, 0.3f, 1.0f));
    fixture.use(material);
    fixture.light->setIntensity(intensity);
    return renderCenter(fixture.scene, mode, out);
  };
  PhColor lit, dark;
  if (!seen(PhShadingMode::Full, 2.0f, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(seen(PhShadingMode::Full, 0.0f, dark));
  EXPECT_GT(lit.g, dark.g + 0.3f);
  for (const PhShadingMode mode : {PhShadingMode::Simple, PhShadingMode::Solid,
                                   PhShadingMode::Wireframe}) {
    ASSERT_TRUE(seen(mode, 2.0f, lit));
    ASSERT_TRUE(seen(mode, 0.0f, dark));
    EXPECT_NEAR(lit.g, dark.g, 0.01f) << static_cast<int>(mode);
  }
  ASSERT_TRUE(seen(PhShadingMode::Simple, 0.0f, dark));
  EXPECT_GT(dark.g, 0.5f) << "seen without a light";
  EXPECT_GT(dark.g, dark.r + 0.1f);
}

// ── Solid ────────────────────────────────────────────────────────────────────

TEST_F(PhShadingModeRender, SolidShowsTheShapeAndNothingOfTheMaterial) {
  const auto seen = [](const PhColor &color, float tilt, bool transparent,
                       PhColor &out) {
    ShadingSceneFixture fixture;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(color);
    material->setDoubleSided(true);
    material->setTransparent(transparent);
    fixture.use(material);
    fixture.scene.rootNode()->getChild(0)->setEulerAngles({tilt, 0.0f, 0.0f});
    return renderCenter(fixture.scene, PhShadingMode::Solid, out);
  };
  PhColor red;
  if (!seen(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 0.0f, false, red))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(red.r, 0.5f);
  EXPECT_LT(red.r, 0.95f);
  EXPECT_NEAR(red.r, red.g, 0.05f) << "grey";
  EXPECT_NEAR(red.g, red.b, 0.05f);

  PhColor blue;
  ASSERT_TRUE(seen(PhColor(0.0f, 0.0f, 0.1f, 0.2f), 0.0f, false, blue));
  EXPECT_NEAR(red.r, blue.r, 0.01f);
  EXPECT_NEAR(red.b, blue.b, 0.01f);

  // One that faces elsewhere can be told from it, and is seen from behind too.
  PhColor leaning, behind;
  ASSERT_TRUE(seen(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 50.0f, false, leaning));
  EXPECT_GT(std::abs(leaning.g - red.g), 0.03f);
  ASSERT_TRUE(seen(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 180.0f, false, behind));
  EXPECT_NEAR(behind.g, red.g, 0.02f);

  // What is in a glass case is not hidden by it.
  PhColor glass;
  ASSERT_TRUE(seen(PhColor(1.0f, 1.0f, 1.0f, 1.0f), 0.0f, true, glass));
  EXPECT_GT(glass.g, 0.05f);
  EXPECT_LT(glass.g, red.g * 0.8f);
}

// ── The two axes stay separate ───────────────────────────────────────────────

// Switching modes back and forth has to keep working: each mode builds its own
// pipeline, and the shared cache means the previous one is still there. A
// material that cached a pointer for one mode and reused it for another would
// draw the wrong thing on the way back.
TEST_F(PhShadingModeRender, ModesCanBeSwitchedBackAndForth) {
  ShadingSceneFixture fixture;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.9f, 0.9f, 0.9f, 1.0f));
  fixture.use(material);

  PhColor firstFull;
  if (!renderCenter(fixture.scene, PhShadingMode::Full, firstFull))
    GTEST_SKIP() << "offscreen render unavailable";

  PhColor wire;
  ASSERT_TRUE(renderCenter(fixture.scene, PhShadingMode::Wireframe, wire));
  PhColor simple;
  ASSERT_TRUE(renderCenter(fixture.scene, PhShadingMode::Simple, simple));
  PhColor solid;
  ASSERT_TRUE(renderCenter(fixture.scene, PhShadingMode::Solid, solid));

  PhColor againFull;
  ASSERT_TRUE(renderCenter(fixture.scene, PhShadingMode::Full, againFull));
  EXPECT_NEAR(firstFull.r, againFull.r, 0.01f);
  EXPECT_NEAR(firstFull.g, againFull.g, 0.01f);
  EXPECT_NEAR(firstFull.b, againFull.b, 0.01f);
}
