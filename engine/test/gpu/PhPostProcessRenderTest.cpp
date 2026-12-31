#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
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

#include <cmath>
#include <memory>

#include <gtest/gtest.h>

// The scene renders in linear HDR and the post-process chain turns that into a
// display image: exposure, then a tone curve, then FXAA. These drive the chain
// through a real render and read the result back, because every property that
// matters here -- that a highlight above one survives to be tone-mapped, that
// exposure moves it, that FXAA only touches edges -- is invisible until the
// pixels come back.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhPostProcessRender : public ::testing::Test {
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

bool PhPostProcessRender::_engineReady = false;

// An unlit plane filling the view: whatever colour it is given lands in the HDR
// target directly, so the chain is the only thing between it and the readback.
struct FlatSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> plane;
  std::shared_ptr<PhUnlitMaterial3dResource> material;

  explicit FlatSceneFixture(const PhColor &color) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(100.0f, 100.0f));
    material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);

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
};

struct RenderOptions {
  PhToneMapping toneMapping = PhToneMapping::None;
  float exposure = 1.0f;
  bool fxaa = false;
};

bool renderCenter(PhScene3d &scene, const RenderOptions &options,
                  PhColor &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(options.toneMapping);
  renderer.postProcess().setExposure(options.exposure);
  renderer.postProcess().setFxaaEnabled(options.fxaa);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(32, 32);
  return true;
}

} // namespace

// ── Exposure ─────────────────────────────────────────────────────────────────

// Exposure multiplies the scene before the curve, so it is the knob that moves
// a whole frame's brightness without touching a single material.
TEST_F(PhPostProcessRender, ExposureScalesTheImage) {
  FlatSceneFixture fixture(PhColor(0.5f, 0.5f, 0.5f, 1.0f));

  PhColor dim;
  if (!renderCenter(fixture.scene, {PhToneMapping::ACES, 0.25f, false}, dim))
    GTEST_SKIP() << "offscreen render unavailable";

  PhColor bright;
  ASSERT_TRUE(
      renderCenter(fixture.scene, {PhToneMapping::ACES, 4.0f, false}, bright));

  EXPECT_GT(bright.r, dim.r + 0.2f);
}

// ── Tone mapping ─────────────────────────────────────────────────────────────

// The point of rendering in HDR: a value above one still carries information.
// Without a curve it clips to white; with one it stays distinguishable from a
// surface that was merely at one.
TEST_F(PhPostProcessRender, ToneMappingRecoversValuesAboveOne) {
  FlatSceneFixture atOne(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  FlatSceneFixture aboveOne(PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  PhColor clippedAtOne;
  if (!renderCenter(atOne.scene, {PhToneMapping::None, 1.0f, false},
                    clippedAtOne))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor clippedAboveOne;
  ASSERT_TRUE(renderCenter(aboveOne.scene, {PhToneMapping::None, 4.0f, false},
                           clippedAboveOne));

  // Clamped: four times the light reads exactly the same as one times it.
  EXPECT_NEAR(clippedAtOne.r, clippedAboveOne.r, 0.02f);

  PhColor gradedAtOne;
  ASSERT_TRUE(renderCenter(atOne.scene, {PhToneMapping::ACES, 1.0f, false},
                           gradedAtOne));
  PhColor gradedAboveOne;
  ASSERT_TRUE(renderCenter(aboveOne.scene, {PhToneMapping::ACES, 4.0f, false},
                           gradedAboveOne));

  // Curved: the brighter surface is still the brighter surface.
  EXPECT_GT(gradedAboveOne.r, gradedAtOne.r + 0.05f);
}

// Each curve is a different look, so each has to actually be reachable, and
// they have to disagree. Reinhard divides, so it darkens everything. ACES is a
// filmic S-curve: it *lifts* the mid tones and only compresses near white --
// which is why a scene graded with it reads brighter, not dimmer.
TEST_F(PhPostProcessRender, EachToneCurveProducesADifferentImage) {
  FlatSceneFixture fixture(PhColor(0.6f, 0.6f, 0.6f, 1.0f));

  PhColor none;
  if (!renderCenter(fixture.scene, {PhToneMapping::None, 1.0f, false}, none))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor reinhard;
  ASSERT_TRUE(renderCenter(fixture.scene,
                           {PhToneMapping::Reinhard, 1.0f, false}, reinhard));
  PhColor aces;
  ASSERT_TRUE(
      renderCenter(fixture.scene, {PhToneMapping::ACES, 1.0f, false}, aces));

  EXPECT_LT(reinhard.r, none.r);
  EXPECT_GT(aces.r, none.r);
  EXPECT_GT(std::abs(reinhard.r - aces.r), 0.02f);
}

// Where the two curves agree is at the top: both have to bring a value well
// above one back inside the display range, which is the whole job.
TEST_F(PhPostProcessRender, EveryToneCurveContainsAnOverbrightValue) {
  FlatSceneFixture fixture(PhColor(1.0f, 1.0f, 1.0f, 1.0f));

  PhColor reinhard;
  if (!renderCenter(fixture.scene, {PhToneMapping::Reinhard, 8.0f, false},
                    reinhard))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor aces;
  ASSERT_TRUE(
      renderCenter(fixture.scene, {PhToneMapping::ACES, 8.0f, false}, aces));

  EXPECT_LE(reinhard.r, 1.0f);
  EXPECT_LE(aces.r, 1.0f);
  // And neither simply clipped: an eight-times-overbright surface still has to
  // be brighter than the same surface at one.
  PhColor acesAtOne;
  ASSERT_TRUE(renderCenter(fixture.scene, {PhToneMapping::ACES, 1.0f, false},
                           acesAtOne));
  EXPECT_GT(aces.r, acesAtOne.r);
}

// The later curves against their formulas worked out here: a grey as bright as
// the middle, and a colour ten times as bright as white, where they differ.
TEST_F(PhPostProcessRender, TheLaterCurvesKeepWhatEachIsFor) {
  const auto shown = [](const PhColor &color, PhToneMapping mode,
                        float exposure) {
    FlatSceneFixture fixture(color);
    PhColor out;
    return renderCenter(fixture.scene, {mode, exposure, false}, out)
               ? out
               : PhColor(-1.0f, -1.0f, -1.0f, -1.0f);
  };
  // As light, of what is shown.
  const auto light = [](float seen) { return std::pow(seen, 2.2f); };
  const float middle = std::pow(0.18f, 1.0f / 2.2f);
  const PhColor grey(middle, middle, middle, 1.0f);
  if (shown(grey, PhToneMapping::None, 1.0f).a < 0.0f)
    GTEST_SKIP() << "offscreen render unavailable";

  // A grey stays grey, and about as bright.
  for (const PhToneMapping mode :
       {PhToneMapping::Neutral, PhToneMapping::AgX, PhToneMapping::GT7}) {
    const PhColor out = shown(grey, mode, 1.0f);
    SCOPED_TRACE(static_cast<int>(mode));
    EXPECT_NEAR(out.r, out.b, 0.006f);
    EXPECT_NEAR(light(out.r), 0.18f, 0.045f);
  }
  EXPECT_NEAR(light(shown(grey, PhToneMapping::Neutral, 1.0f).r), 0.14f,
              0.004f);

  // An ordinary colour is what it was, but for what mirrors in it.
  const PhColor brick(0.7f, 0.35f, 0.3f, 1.0f);
  const PhColor kept = shown(brick, PhToneMapping::Neutral, 1.0f);
  const float dark = light(0.3f);
  const float off = dark < 0.08f ? dark - 6.25f * dark * dark : 0.04f;
  EXPECT_NEAR(light(kept.r), light(0.7f) - off, 0.006f);
  EXPECT_NEAR(light(kept.g), light(0.35f) - off, 0.006f);

  // A strong blue lamp: clipped it stays all blue, and AgX makes it pale.
  const PhColor blue(0.1f, 0.2f, 1.0f, 1.0f);
  const PhColor clipped = shown(blue, PhToneMapping::None, 8.0f);
  const PhColor agx = shown(blue, PhToneMapping::AgX, 8.0f);
  EXPECT_LT(clipped.r, 0.35f);
  EXPECT_GT(agx.r, clipped.r + 0.15f);
  EXPECT_GT(agx.b, agx.r);
  // Its looks: the one takes the blue out of a grey, the other darkens it.
  const PhColor plain = shown(grey, PhToneMapping::AgX, 1.0f);
  const PhColor golden = shown(grey, PhToneMapping::AgXGolden, 1.0f);
  const PhColor punchy = shown(grey, PhToneMapping::AgXPunchy, 1.0f);
  EXPECT_GT(golden.r, golden.b + 0.1f);
  EXPECT_LT(punchy.r, plain.r - 0.05f);

  // White is under the display's, and what is brighter goes on getting nearer.
  const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
  for (const PhToneMapping mode :
       {PhToneMapping::Neutral, PhToneMapping::AgX, PhToneMapping::GT7}) {
    SCOPED_TRACE(static_cast<int>(mode));
    const float one = shown(white, mode, 1.0f).r;
    const float eight = shown(white, mode, 8.0f).r;
    EXPECT_LT(one, 0.97f);
    EXPECT_GT(one, 0.75f);
    EXPECT_GT(eight, one + 0.02f);
    EXPECT_LE(eight, 1.0f);
  }
  // By its formula: 0.835 of the display's white.
  EXPECT_NEAR(light(shown(white, PhToneMapping::GT7, 1.0f).r), 0.835f, 0.012f);
}

// ── FXAA ─────────────────────────────────────────────────────────────────────

// FXAA blurs along edges only. A flat surface has none, so switching it on must
// leave the image alone -- if it softened everything it would just be a blur.
TEST_F(PhPostProcessRender, FxaaLeavesFlatAreasUntouched) {
  FlatSceneFixture fixture(PhColor(0.4f, 0.6f, 0.8f, 1.0f));

  PhColor plain;
  if (!renderCenter(fixture.scene, {PhToneMapping::None, 1.0f, false}, plain))
    GTEST_SKIP() << "offscreen render unavailable";

  PhColor filtered;
  ASSERT_TRUE(
      renderCenter(fixture.scene, {PhToneMapping::None, 1.0f, true}, filtered));

  EXPECT_NEAR(plain.r, filtered.r, 0.01f);
  EXPECT_NEAR(plain.g, filtered.g, 0.01f);
  EXPECT_NEAR(plain.b, filtered.b, 0.01f);
}

// A hard silhouette against the clear colour is what FXAA exists for: sampled
// across the edge, the filtered image has to land somewhere between the two
// sides rather than on one of them.
TEST_F(PhPostProcessRender, FxaaSoftensASilhouetteEdge) {
  // A small quad rotated off-axis, so its edge crosses the pixel grid
  // diagonally and aliases.
  std::vector<std::shared_ptr<void>> keepAlive;
  auto build = [&keepAlive](PhScene3d &scene) {
    auto quad = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(4.0f, 4.0f));
    keepAlive.push_back(quad);
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    keepAlive.push_back(material);

    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Quad"));
    node->transform().setRotation(PhQuaternionf(PhVector3f::UnitY(), 0.6f));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(quad));
    node->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 5.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  };

  // Count pixels that are neither background nor full quad. Anti-aliasing is
  // exactly the production of those intermediate values, and PhImage does not
  // copy, so the counting happens while the render is still in scope.
  auto countPartial = [&](bool fxaa, int &out) {
    PhScene3d scene;
    build(scene);
    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(fxaa);
    if (!renderer.render(scene))
      return false;
    const PhImage *image = renderer.image();
    if (!image)
      return false;

    int partial = 0;
    for (int y = 0; y < image->height(); ++y)
      for (int x = 0; x < image->width(); ++x) {
        const float r = image->getPixel(x, y).r;
        if (r > 0.1f && r < 0.9f)
          ++partial;
      }
    out = partial;
    return true;
  };

  int plain = 0;
  if (!countPartial(false, plain))
    GTEST_SKIP() << "offscreen render unavailable";
  int filtered = 0;
  ASSERT_TRUE(countPartial(true, filtered));

  EXPECT_GT(filtered, plain);
}

// ── Overlays sit outside the chain ───────────────────────────────────────────

// The grid draws after tone mapping, so a tone curve must not change it. This
// is the whole reason the overlay pass exists: a curve that dimmed the grid
// would be grading a reference marking as if it were light in the scene.
TEST_F(PhPostProcessRender, ToneMappingDoesNotTouchOverlays) {
  auto sampleGrid = [](PhToneMapping toneMapping, PhColor &out) {
    PhScene3d scene;
    auto *gridNode =
        scene.createNodeWithComponent("GridRendererComponent3d", "Grid");
    if (!gridNode)
      return false;

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 2.0f, 4.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());

    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(toneMapping);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene))
      return false;
    const PhImage *image = renderer.image();
    if (!image)
      return false;

    // Brightest pixel in the frame: whatever grid line the view caught.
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

  PhColor ungraded;
  if (!sampleGrid(PhToneMapping::None, ungraded))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor graded;
  ASSERT_TRUE(sampleGrid(PhToneMapping::ACES, graded));

  ASSERT_GT(ungraded.r + ungraded.g + ungraded.b, 0.05f)
      << "the grid drew nothing, so this proves nothing";
  EXPECT_NEAR(ungraded.r, graded.r, 0.01f);
  EXPECT_NEAR(ungraded.g, graded.g, 0.01f);
  EXPECT_NEAR(ungraded.b, graded.b, 0.01f);
}
