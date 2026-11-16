#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include <math/PhTransform.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhGridRendererComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <algorithm>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// Rendering a scene from a camera the caller names, as the runtime would.
//
// Both halves of that sentence are load-bearing and neither was expressible
// before: render(scene) always took the scene's own camera, and renderEditor()
// takes one but brings the grid, the gizmos and the selection outline with it.
// A camera preview needs exactly the combination in between -- this camera,
// none of the editor's furniture.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhNamedCameraRender : public ::testing::Test {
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

bool PhNamedCameraRender::_engineReady = false;

// A red quad at the origin and two cameras: one looking at it, one looking the
// other way. Which picture comes back says which camera was used, with no
// measurement subtler than "is there anything there".
struct TwoCameraFixture {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> facing;
  std::shared_ptr<PhCameraComponent3d> away;
  std::vector<std::shared_ptr<void>> keepAlive;

  TwoCameraFixture() {
    scene.setAmbientLight(PhColor(1.0f, 1.0f, 1.0f, 1.0f));

    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(20.0f, 20.0f));
    keepAlive.push_back(mesh);
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    keepAlive.push_back(material);

    auto *floor =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Floor"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
    floor->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    floor->addComponent(std::move(renderer));

    facing =
        addCamera("Facing", PhVector3f(0.0f, 6.0f, 0.01f), PhVector3f::Zero());
    // Above the floor looking up: the plane is behind it, so it sees nothing.
    away = addCamera("Away", PhVector3f(0.0f, 6.0f, 0.01f),
                     PhVector3f(0.0f, 60.0f, 0.01f));
  }

  std::shared_ptr<PhCameraComponent3d> addCamera(const char *name,
                                                 const PhVector3f &position,
                                                 const PhVector3f &target) {
    auto *node =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(position);
    node->transform().lookAt(target);
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    node->addComponent(camera);
    return camera;
  }
};

// How much of the frame is not the clear colour. A count rather than one pixel:
// the grid is thin lines that no single sample is guaranteed to land on.
int litPixels(const PhImage &image) {
  int count = 0;
  for (int y = 0; y < image.height(); ++y)
    for (int x = 0; x < image.width(); ++x) {
      const PhColor pixel = image.getPixel(x, y);
      if (pixel.r > 0.02f || pixel.g > 0.02f || pixel.b > 0.02f)
        ++count;
    }
  return count;
}

// Skip on a missing GPU, fail on a broken render. Treating the two the same --
// skipping whenever render() says no -- would let a regression report itself as
// "no display here" and never be seen.
void configure(PhScene3dRenderer &renderer) {
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
}

} // namespace

// A virtual camera given measured optics draws a thing on the pixels the real
// camera saw it on. Off-centre, with non-square pixels, and to the pixel: each
// edge sits a quarter of a pixel from a pixel centre, on the side that makes
// half a pixel's slip either way change which pixels are lit.
TEST_F(PhNamedCameraRender, IntrinsicsDrawThingsOnThePixelsTheyProjectTo) {
  PhCameraIntrinsics k;
  k.width = 256;
  k.height = 144;
  k.fx = 300.0f;
  k.fy = 280.0f;
  k.cx = 140.25f;
  k.cy = 60.5f;

  // Optical frame (y down) -> this camera node's frame (y up).
  const PhVector3f a = k.deproject(155.25f, 32.25f, 2.0f);
  const PhVector3f b = k.deproject(185.75f, 60.75f, 2.0f);

  PhScene3d scene;
  auto mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(b.x() - a.x(), b.y() - a.y()));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  material->setDoubleSided(true);

  auto *card =
      scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Card"));
  card->transform().setPosition(
      PhVector3f(0.5f * (a.x() + b.x()), -0.5f * (a.y() + b.y()), 2.0f));
  // The plane lies flat; stood up, it is square on to the camera.
  card->transform().setRotation(PhQuaternionf(
      PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
  card->addComponent(std::move(meshComp));
  auto cardRenderer = std::make_shared<PhMeshRendererComponent3d>();
  cardRenderer->setMaterialAt(0, material);
  card->addComponent(std::move(cardRenderer));

  auto *eye = scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  camera->setPerspective(60.0f, 0.1f, 100.0f);
  camera->setIntrinsics(k);
  eye->addComponent(camera);
  ASSERT_EQ(camera->getResolution(), PhVector2i(256, 144));

  PhScene3dRenderer renderer;
  renderer.setSize(256, 144);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(scene, *camera));
  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);

  int left = image->width(), right = -1, top = image->height(), bottom = -1;
  for (int y = 0; y < image->height(); ++y)
    for (int x = 0; x < image->width(); ++x)
      if (image->getPixel(x, y).r > 0.5f) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
  EXPECT_EQ(left, 156);
  EXPECT_EQ(right, 185);
  EXPECT_EQ(top, 33);
  EXPECT_EQ(bottom, 60);
}

// A request that says where the eye is and what its lens is: the same to the
// pixel as a camera there, with no camera in the scene, on a node somewhere
// else. The picture says which place it was drawn from, and a new place draws
// anew although nothing else has changed.
TEST_F(PhNamedCameraRender, AnEyeDrawsFromWhereTheRequestSays) {
  PhCameraIntrinsics k;
  k.width = 256;
  k.height = 144;
  k.fx = 300.0f;
  k.fy = 280.0f;
  k.cx = 140.25f;
  k.cy = 60.5f;
  const PhVector3f a = k.deproject(155.25f, 32.25f, 2.0f);
  const PhVector3f b = k.deproject(185.75f, 60.75f, 2.0f);

  auto scene = std::make_shared<PhScene3d>();
  auto mesh = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(b.x() - a.x(), b.y() - a.y()));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  material->setDoubleSided(true);

  // The rig is moved and turned about; the eye on it ends up at the origin of
  // the world, looking as a fresh camera does.
  auto *rig = scene->getRootNode()->addChild(std::make_unique<PhNode3d>("Rig"));
  const PhQuaternionf turn(PhVector3f(0.0f, 1.0f, 0.0f), 0.7f);
  rig->transform().setPosition(PhVector3f(3.0f, 1.0f, -2.0f));
  rig->transform().setRotation(turn);
  rig->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  const PhMatrix4f eyeOnRig(rig->getWorldMatrix().inverse());

  auto *card =
      scene->getRootNode()->addChild(std::make_unique<PhNode3d>("Card"));
  card->transform().setPosition(
      PhVector3f(0.5f * (a.x() + b.x()), -0.5f * (a.y() + b.y()), 2.0f));
  card->transform().setRotation(PhQuaternionf(
      PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
  card->addComponent(std::move(meshComp));
  auto cardRenderer = std::make_shared<PhMeshRendererComponent3d>();
  cardRenderer->setMaterialAt(0, material);
  card->addComponent(std::move(cardRenderer));

  PhSceneRuntime runtime(scene);
  PhSceneRenderRequest request;
  request.viewportId = 1;
  request.width = k.width;
  request.height = k.height;
  request.clearColor = kClearColor;
  request.editorView = false;
  request.cameraId = rig->getId();
  request.eye.enabled = true;
  request.eye.anchorFromEye = eyeOnRig;
  request.eye.lens = k;
  request.eye.nearPlane = 0.1f;
  request.eye.farPlane = 100.0f;
  request.eye.tag = 101;
  runtime.setRenderRequest(request);
  runtime.update();
  auto frame = runtime.latestFrame(1);
  // A read-back picked up on a later step.
  for (int i = 0; i < 40 && (!frame || frame->frameIndex != 101); ++i) {
    runtime.update();
    frame = runtime.latestFrame(1);
  }
  if (!frame)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(frame->frameIndex, 101u);
  ASSERT_EQ(frame->width, 256);

  int left = frame->width, right = -1, top = frame->height, bottom = -1;
  for (int y = 0; y < frame->height; ++y)
    for (int x = 0; x < frame->width; ++x)
      if (frame->rgba[(static_cast<size_t>(y) * frame->width + x) * 4] > 127) {
        left = std::min(left, x);
        right = std::max(right, x);
        top = std::min(top, y);
        bottom = std::max(bottom, y);
      }
  // FXAA runs here, as it does for any view: within a pixel, not to it.
  EXPECT_NEAR(left, 156, 1);
  EXPECT_NEAR(right, 185, 1);
  EXPECT_NEAR(top, 33, 1);
  EXPECT_NEAR(bottom, 60, 1);

  // A step of the head: the same scene, a picture from there.
  request.eye.anchorFromEye = PhMatrix4f(
      eyeOnRig * PhTransformf(PhVector3f(0.02f, 0.0f, 0.0f)).toMatrix());
  request.eye.tag = 102;
  runtime.setRenderRequest(request);
  for (int i = 0; i < 40 && runtime.latestFrame(1)->frameIndex != 102; ++i)
    runtime.update();
  EXPECT_EQ(runtime.latestFrame(1)->frameIndex, 102u);
}

// The camera passed in is the one used, not the scene's. Setting the scene's
// runtime camera to the other one is the whole point: a caller that names a
// camera and silently gets a different one has no way to notice.
TEST_F(PhNamedCameraRender, TheNamedCameraIsTheOneUsed) {
  TwoCameraFixture fixture;
  fixture.scene.setRuntimeCamera(fixture.away.get());

  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(fixture.scene, *fixture.facing));
  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);
  const int facingLit = litPixels(*image);
  EXPECT_GT(facingLit, 64 * 64 / 4)
      << "the scene's own camera was used instead of the one named";

  // And the converse, so the test cannot pass by the floor simply being
  // visible from everywhere.
  fixture.scene.setRuntimeCamera(fixture.facing.get());
  ASSERT_TRUE(renderer.render(fixture.scene, *fixture.away));
  EXPECT_LT(litPixels(*renderer.image()), facingLit / 4)
      << "a camera pointed away from the floor still rendered it";
}

// A runtime render carries none of the editor's furniture. The preview exists
// to answer what a camera will produce, and a grid drawn across it answers a
// different question.
TEST_F(PhNamedCameraRender, ARuntimeRenderLeavesTheEditorGridOut) {
  TwoCameraFixture fixture;
  // Nothing but the grid in view, so any lit pixel is the grid.
  auto *floor = fixture.scene.getRootNode()->getChild(0);
  ASSERT_NE(floor, nullptr);
  floor->setActive(false);

  auto *gridNode = fixture.scene.getRootNode()->addChild(
      std::make_unique<PhNode3d>("EditorGrid"));
  gridNode->setFlag(PhNodeFlag::EditorOnly);
  auto grid = std::make_shared<PhGridRendererComponent3d>();
  grid->setFlag(PhComponentFlag::EditorOnly);
  gridNode->addComponent(grid);

  PhScene3dRenderer renderer;
  configure(renderer);
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.renderEditor(fixture.scene, *fixture.facing, {}));
  const int editorLit = litPixels(*renderer.image());
  ASSERT_GT(editorLit, 0) << "the editor render drew no grid to leave out";

  ASSERT_TRUE(renderer.render(fixture.scene, *fixture.facing));
  EXPECT_EQ(litPixels(*renderer.image()), 0)
      << "a runtime render drew the editor grid";
}
