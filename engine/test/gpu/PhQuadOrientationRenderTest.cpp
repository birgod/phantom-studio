#include <PhCameraComponent3d.hpp>
#include <PhColor.hpp>
#include <PhEngine.hpp>
#include <PhImage.hpp>
#include <PhImageTextureResource.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhPostProcessChain.hpp>
#include <PhPrimitiveMesh3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dRenderer.hpp>
#include <PhUnlitMaterial3dResource.hpp>
#include <gtest/gtest.h>
#include <memory>

// Which way up a picture comes out cannot be reasoned about from the vertex
// data alone -- it depends on the row order of the upload, the sampler's V
// origin and the projection, and getting it backwards leaves an image that is
// wrong in the one way that still looks like a picture. So this renders one and
// reads the pixel back.
//
// makeQuadGeometry() is what a media player, and anything else that shows a
// picture in a 3D scene, draws on. That is the contract under test.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhQuadOrientationRender : public ::testing::Test {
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

bool PhQuadOrientationRender::_engineReady = false;

// Red over blue, split across the middle row, with green added to the left
// half. Row 0 is the top of a picture and column 0 its left edge, which is the
// whole point of the test.
std::shared_ptr<PhImageTextureResource> redOverBlueGreenLeft() {
  constexpr int kSize = 16;
  PhImage image(kSize, kSize, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      image.setPixel(x, y,
                     PhColor(y < kSize / 2 ? 1.0f : 0.0f,
                             x < kSize / 2 ? 1.0f : 0.0f,
                             y < kSize / 2 ? 0.0f : 1.0f, 1.0f));

  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  return texture;
}

// The quad face-on, filling the middle of the frame. Unlit with no tone curve,
// so what is read back is what was authored.
struct QuadSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> quad;

  QuadSceneFixture() {
    quad = std::make_shared<PhMesh3dResource>();
    quad->setMesh(PhPrimitiveMesh3d::makeQuadGeometry(2.0f, 2.0f));
    quad->prepareGpuResources();

    auto *quadNode = new PhNode3d("Quad");
    scene.getRootNode()->addChild(quadNode);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhSharedRef<PhMesh3dResource>(quad));
    quadNode->addComponent(std::move(meshComp));

    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColorMap(
        std::static_pointer_cast<PhTextureResource>(redOverBlueGreenLeft()));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    quadNode->addComponent(std::move(renderer));

    // The quad faces +Z, so the camera has to be on that side to see its front.
    auto *cameraNode = new PhNode3d("Camera");
    scene.getRootNode()->addChild(cameraNode);
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 0.0f, 3.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }
};

} // namespace

TEST_F(PhQuadOrientationRender, ThePictureComesOutUprightAndUnmirrored) {
  QuadSceneFixture fixture;

  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  ASSERT_TRUE(renderer.render(fixture.scene));

  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);

  // Well inside each half of the quad, which covers roughly rows 14..50 of the
  // frame: near enough to the middle that the split cannot be mistaken for the
  // background, far enough from it that one row either way does not decide it.
  const PhColor top = image->getPixel(32, 22);
  const PhColor bottom = image->getPixel(32, 42);

  EXPECT_GT(top.r, 0.5f) << "the top of the picture is not at the top";
  EXPECT_LT(top.b, 0.5f);
  EXPECT_GT(bottom.b, 0.5f) << "the bottom of the picture is not at the bottom";
  EXPECT_LT(bottom.r, 0.5f);

  // Left handed: looking at the quad's front, its first column is on the left.
  EXPECT_GT(image->getPixel(22, 32).g, 0.5f)
      << "the left of the picture is not on the left";
  EXPECT_LT(image->getPixel(42, 32).g, 0.5f)
      << "the right of the picture is not on the right";
}
