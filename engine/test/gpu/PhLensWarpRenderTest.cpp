#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhLensWarp.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/calibration/PhLensResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// Drawing through a lens: a thing has to come out on the pixel the lens's own
// numbers say, which is what lets a CG object lie on what the real lens saw.
namespace {

class PhLensWarpRender : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() {
    _ready = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhLensWarpRender::_ready = false;

constexpr int kWidth = 960;
constexpr int kHeight = 540;

PhCameraIntrinsics bentLens() {
  PhCameraIntrinsics k;
  k.width = kWidth;
  k.height = kHeight;
  k.fx = 620.0f;
  k.fy = 625.0f;
  k.cx = 490.5f;
  k.cy = 262.25f;
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.32f, 0.11f, 0.002f, -0.0015f, -0.02f};
  return k;
}

// Small white cards square on to a camera at the origin, each at a known place
// in the optical frame.
struct CardScene {
  PhScene3d scene;
  std::vector<PhVector3f> places;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::vector<std::shared_ptr<void>> keep;

  explicit CardScene(const PhCameraIntrinsics &k) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setDoubleSided(true);
    keep.push_back(material);
    const float z = 2.0f;
    const float size = 0.05f; // about 15 px
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(size, size));
    keep.push_back(mesh);
    // In the middle, along the edges and into the corners, where it bends most.
    for (const float u : {0.06f, 0.3f, 0.5f, 0.72f, 0.94f})
      for (const float v : {0.08f, 0.5f, 0.92f}) {
        const PhVector3f at = k.deproject(u * kWidth, v * kHeight, z);
        places.push_back(at);
        auto *card =
            scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Card"));
        card->transform().setPosition(PhVector3f(at.x(), -at.y(), at.z()));
        card->transform().setRotation(PhQuaternionf(
            PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
        auto meshComponent = std::make_shared<PhMeshComponent3d>();
        meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
        card->addComponent(std::move(meshComponent));
        auto renderer = std::make_shared<PhMeshRendererComponent3d>();
        renderer->setMaterialAt(0, material);
        card->addComponent(std::move(renderer));
      }
    auto *eye =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    camera = std::make_shared<PhCameraComponent3d>();
    camera->setPerspective(50.0f, 0.1f, 50.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    camera->setIntrinsics(k);
    eye->addComponent(camera);
  }
};

// Where the card nearest `near` came out: the middle of the lit pixels around
// it.
bool centreNear(const PhImage &image, const PhVector2f &near, PhVector2f &out,
                bool byAlpha = false) {
  const int reach = 30;
  float sumX = 0.0f, sumY = 0.0f, weight = 0.0f;
  for (int y = std::max(0, static_cast<int>(near.y()) - reach);
       y < std::min(image.height(), static_cast<int>(near.y()) + reach); ++y)
    for (int x = std::max(0, static_cast<int>(near.x()) - reach);
         x < std::min(image.width(), static_cast<int>(near.x()) + reach); ++x) {
      const PhColor pixel = image.getPixel(x, y);
      const float lit = byAlpha ? pixel.a : pixel.r;
      if (lit > 0.1f) {
        sumX += lit * static_cast<float>(x);
        sumY += lit * static_cast<float>(y);
        weight += lit;
      }
    }
  if (weight <= 0.0f)
    return false;
  out = PhVector2f(sumX / weight, sumY / weight);
  return true;
}

void configure(PhScene3dRenderer &renderer) {
  renderer.setSize(kWidth, kHeight);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
}

} // namespace

TEST_F(PhLensWarpRender, ThingsComeOutWhereTheLensSays) {
  const PhCameraIntrinsics k = bentLens();
  CardScene fixture(k);
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera));
  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);

  for (const PhVector3f &place : fixture.places) {
    const PhVector2f expected = k.project(place);
    PhVector2f found;
    ASSERT_TRUE(centreNear(*image, expected, found))
        << "nothing near " << expected.x() << ", " << expected.y();
    EXPECT_NEAR(found.x(), expected.x(), 0.4f);
    EXPECT_NEAR(found.y(), expected.y(), 0.4f);
  }
}

// And the bending is really what does it: straight, the same things are
// elsewhere.
TEST_F(PhLensWarpRender, WithoutDrawingTheBendThingsStayStraight) {
  const PhCameraIntrinsics k = bentLens();
  CardScene fixture(k);
  fixture.camera->setDrawDistortion(false);
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera));
  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);

  PhCameraIntrinsics straight = k;
  straight.distortion = PhLensDistortion::None;
  float apart = 0.0f;
  for (const PhVector3f &place : fixture.places) {
    const PhVector2f expected = straight.project(place);
    PhVector2f found;
    if (!centreNear(*image, expected, found))
      continue;
    EXPECT_NEAR(found.x(), expected.x(), 0.4f);
    EXPECT_NEAR(found.y(), expected.y(), 0.4f);
    const PhVector2f bent = k.project(place);
    apart = std::max(
        apart, std::hypot(bent.x() - expected.x(), bent.y() - expected.y()));
  }
  EXPECT_GT(apart, 20.0f) << "this lens has to be one that visibly bends";
}

// The other road to a picture: into a texture, as a 2D layer shows a camera.
TEST_F(PhLensWarpRender, ATextureTargetBendsTheSame) {
  const PhCameraIntrinsics k = bentLens();
  CardScene fixture(k);
  auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(kWidth, kHeight);
  target->enable();
  // As configure() does for the renderer: a curve saturates a card's soft edge,
  // and its middle can then only be read to the half pixel.
  target->postProcessChain().setToneMapping(PhToneMapping::None);
  target->postProcessChain().setFxaaEnabled(false);
  fixture.camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));

  // What draws target textures: a view of anything else.
  auto *other = fixture.scene.getRootNode()->addChild(
      std::make_unique<PhNode3d>("Other"));
  auto viewer = std::make_shared<PhCameraComponent3d>();
  viewer->setPerspective(50.0f, 0.1f, 50.0f);
  other->addComponent(viewer);

  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(fixture.scene, *viewer));

  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  auto commandBuffer = gs->getDevice()->acquireCommandBuffer();
  PhGpuTexture *color = target->getColorTarget();
  ASSERT_NE(color, nullptr);
  PhImage image(kWidth, kHeight, PhPixelFormat::RGBA8);
  ASSERT_TRUE(color->download(*commandBuffer, image.data()));

  for (const PhVector3f &place : fixture.places) {
    const PhVector2f expected = k.project(place);
    PhVector2f found;
    ASSERT_TRUE(centreNear(image, expected, found, /*byAlpha=*/true));
    EXPECT_NEAR(found.x(), expected.x(), 0.4f);
    EXPECT_NEAR(found.y(), expected.y(), 0.4f);
  }
  target->disable();
}

// A camera's zoom through a lens asset: it reaches the picture.
// A tracked zoom moves the lens every frame: the targets have to survive that.
TEST_F(PhLensWarpRender, AZoomBeingTurnedKeepsItsTargets) {
  auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  ASSERT_NE(gs, nullptr);
  PhLensWarp warp;
  auto cb = gs->getDevice()->acquireCommandBuffer();
  PhCameraIntrinsics k = bentLens();
  ASSERT_TRUE(warp.prepare(*cb, k, PhGpuSampleCount::Count1));
  const PhGpuTexture *target = warp.sceneTarget();
  const int width = warp.width();
  const int height = warp.height();
  EXPECT_EQ(width % 64, 0);
  EXPECT_EQ(height % 64, 0);
  int reallocations = 0;
  for (int i = 0; i < 60; ++i) {
    k.fx += 0.1f;
    k.fy += 0.1f;
    ASSERT_TRUE(warp.prepare(*cb, k, PhGpuSampleCount::Count1));
    if (warp.sceneTarget() != target)
      ++reallocations;
    target = warp.sceneTarget();
  }
  // Six pixels of focal length in a second's worth of frames: a few at most.
  EXPECT_LE(reallocations, 2);
  cb->submit();
}

TEST_F(PhLensWarpRender, TheZoomOfALensAssetReachesThePicture) {
  PhCameraIntrinsics wide = bentLens();
  PhCameraIntrinsics tele = wide;
  tele.fx *= 2.0f;
  tele.fy *= 2.0f;
  tele.coeffs = {};
  tele.distortion = PhLensDistortion::BrownConrady;

  auto lens = std::make_shared<PhLensResource>();
  ASSERT_TRUE(lens->addMeasurement(0.0f, 0.0f, wide));
  ASSERT_TRUE(lens->addMeasurement(1.0f, 0.0f, tele));

  CardScene fixture(wide);
  fixture.camera->setLens(PhRef<PhLensResource>(lens));
  fixture.camera->setResolution({kWidth, kHeight});
  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";

  for (const float zoom : {0.0f, 1.0f}) {
    fixture.camera->setZoom(zoom);
    const PhCameraIntrinsics k = lens->intrinsicsAt(zoom, 0.0f);
    ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera));
    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);
    // The middle cards stay in frame at either end.
    const PhVector3f &place = fixture.places[7];
    const PhVector2f expected = k.project(place);
    PhVector2f found;
    ASSERT_TRUE(centreNear(*image, expected, found)) << "zoom " << zoom;
    EXPECT_NEAR(found.x(), expected.x(), 0.5f) << "zoom " << zoom;
    EXPECT_NEAR(found.y(), expected.y(), 0.5f) << "zoom " << zoom;
  }
}
