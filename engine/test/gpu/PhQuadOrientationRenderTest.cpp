#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhMediaTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <memory>

#include <gtest/gtest.h>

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

// Black with a white bottom row, like a video with a white strip along its
// bottom edge: wrapping vertically puts that row right above the top one.
std::shared_ptr<PhImageTextureResource> blackOverWhiteRow(PhTextureWrap wrap) {
  constexpr int kSize = 8;
  PhImage image(kSize, kSize, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      image.setPixel(x, y,
                     y == kSize - 1 ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                                    : PhColor(0.0f, 0.0f, 0.0f, 1.0f));

  auto texture = std::make_shared<PhImageTextureResource>(wrap);
  texture->pushImage(std::make_shared<PhImage>(std::move(image)));
  texture->update();
  return texture;
}

// The quad face-on, filling the middle of the frame. Unlit with no tone curve,
// so what is read back is what was authored.
struct QuadSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> quad;

  explicit QuadSceneFixture(std::shared_ptr<PhImageTextureResource> texture =
                                redOverBlueGreenLeft()) {
    quad = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeQuadGeometry(2.0f, 2.0f));
    quad->prepareGpuResources();

    auto *quadNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Quad"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(quad));
    quadNode->addComponent(std::move(meshComp));

    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColorMap(
        std::static_pointer_cast<PhTextureResource>(std::move(texture)));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    quadNode->addComponent(std::move(renderer));

    // The quad faces +Z, so the camera has to be on that side to see its front.
    auto *cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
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

namespace {

// The red channel of the quad's top row in column `x`, found by walking down
// from the green background (the texture is grey, so r == g on the quad).
float topRowOfTheQuad(const PhImage &image, int x) {
  for (int y = 0; y < image.height(); ++y) {
    const PhColor c = image.getPixel(x, y);
    if (c.g - c.r < 0.5f)
      return c.r;
  }
  return -1.0f;
}

float renderTopEdge(PhTextureWrap wrap) {
  QuadSceneFixture fixture(blackOverWhiteRow(wrap));

  PhScene3dRenderer renderer;
  renderer.setSize(128, 128);
  renderer.setClearColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(fixture.scene) || !renderer.image())
    return -1.0f;
  return topRowOfTheQuad(*renderer.image(), 64);
}

} // namespace

// A picture shown once must not pick up its opposite edge. With Repeat, linear
// filtering blends the first row with the last one (the white bottom strip),
// which is the thin line seen along the top of a video on a plane.
TEST_F(PhQuadOrientationRender, AClampedPictureKeepsItsEdgeClean) {
  const float clamped = renderTopEdge(PhTextureWrap::ClampToEdge);
  ASSERT_GE(clamped, 0.0f) << "the quad was not found";
  EXPECT_LT(clamped, 0.02f) << "the top edge picked up the bottom row";

  // The same picture repeated does blend -- otherwise this test proves nothing.
  const float repeated = renderTopEdge(PhTextureWrap::Repeat);
  ASSERT_GE(repeated, 0.0f) << "the quad was not found";
  EXPECT_GT(repeated, 0.1f);
}

// A frame (video, camera, render target) is one picture and is never tiled; an
// image file may be, as glTF's own default says.
TEST(PhTextureWrapDefaults, FramesClampAndImagesRepeat) {
  using Wrap = PhTextureWrap;
  PhMediaTextureResource media;
  EXPECT_EQ(media.getWrapU(), Wrap::ClampToEdge);
  EXPECT_EQ(media.getWrapV(), Wrap::ClampToEdge);
  PhRenderTextureResource render;
  EXPECT_EQ(render.getWrapU(), Wrap::ClampToEdge);
  EXPECT_EQ(render.getWrapV(), Wrap::ClampToEdge);
  PhImageTextureResource image;
  EXPECT_EQ(image.getWrapU(), Wrap::Repeat);
  EXPECT_EQ(image.getWrapV(), Wrap::Repeat);
}
