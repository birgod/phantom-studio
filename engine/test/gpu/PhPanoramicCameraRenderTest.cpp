#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhEnvironmentMap.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicCameraComponent3d.hpp>

#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A panoramic camera photographs every direction from where it stands and folds
// the six views into one of the layouts an environment is read from. What makes
// it right is not that it produces an image but that a thing in a given
// direction lands where that layout says that direction is -- which is the same
// mapping the environment uses to read it back.
namespace {

class PhPanoramicCameraRender : public ::testing::Test {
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

bool PhPanoramicCameraRender::_engineReady = false;

// A camera at the origin surrounded by coloured plates, one per axis. Unlit, so
// each plate reads as exactly its own colour wherever it lands.
struct PanoramaSceneFixture {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keepAlive;
  PhPanoramicCameraComponent3d *camera = nullptr;
  std::shared_ptr<PhRenderTextureResource> target;

  PanoramaSceneFixture(
      PhEnvironmentLayout layout, int width, int height,
      PhRenderTextureFormat format = PhRenderTextureFormat::RGBA8) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    addPlate(PhVector3f(0.0f, 0.0f, -4.0f), PhColor(1.0f, 0.0f, 0.0f, 1.0f));
    addPlate(PhVector3f(4.0f, 0.0f, 0.0f), PhColor(0.0f, 1.0f, 0.0f, 1.0f));
    addPlate(PhVector3f(0.0f, 4.0f, 0.0f), PhColor(0.0f, 0.0f, 1.0f, 1.0f));
    addPlate(PhVector3f(0.0f, -4.0f, 0.0f), PhColor(1.0f, 1.0f, 0.0f, 1.0f));

    target = std::make_shared<PhRenderTextureResource>();
    target->setSize(width, height);
    target->setFormat(format);
    target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    keepAlive.push_back(target);

    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Panorama"));
    auto component = std::make_shared<PhPanoramicCameraComponent3d>();
    component->setLayout(layout);
    component->setFaceSize(128);
    component->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    camera = component.get();
    node->addComponent(std::move(component));

    // A panoramic camera is not a viewport camera -- it has no view-projection
    // to show a frame with -- so the scene still needs an ordinary one for the
    // frame that carries this work.
    auto *viewNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("View"));
    auto view = std::make_shared<PhCameraComponent3d>();
    viewNode->addComponent(view);
    viewNode->transform().setPosition({0.0f, 0.0f, 12.0f});
    viewNode->transform().lookAt(PhVector3f::Zero());
    view->setResolution({512, 512});
    view->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(view.get());

    // The editor's path: a loaded scene is what makes a component's resources
    // resident. Reaching past this to prepare the target by hand would hide
    // exactly the wiring the camera depends on.
    scene.load();
  }

  // A big plate facing the origin, so it fills the direction it sits in.
  void addPlate(const PhVector3f &position, const PhColor &color) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(1.6f, 24, 16));
    keepAlive.push_back(mesh);
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    keepAlive.push_back(material);

    auto *node =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Plate"));
    node->transform().setPosition(position);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
  }
};

// The panorama is drawn as part of an ordinary frame, so rendering the scene at
// all is what produces it. The viewport itself is incidental here -- what is
// being read is the camera's target texture.
std::shared_ptr<const PhImage> renderPanorama(PanoramaSceneFixture &fixture) {
  PhScene3dRenderer renderer;
  renderer.setSize(32, 32);
  if (!renderer.render(fixture.scene)) {
    ADD_FAILURE() << "the scene did not render at all";
    return nullptr;
  }
  return fixture.target->acquireImage();
}

} // namespace

// Equirectangular: u wraps around Y and v runs from the zenith down, so -Z is
// at the middle of the image, +X a quarter to the right of it, and +Y at the
// top edge. Each plate has to be found where its own direction maps to.
TEST_F(PhPanoramicCameraRender, EquirectangularPutsEachDirectionInItsPlace) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::Equirectangular, 256, 128);

  auto image = renderPanorama(fixture);
  if (!image || !image->isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_EQ(image->width(), 256);

  // -Z is u=0.5, the middle of the row halfway down.
  const PhColor back = image->getPixel(128, 64);
  EXPECT_GT(back.r, 0.4f) << "the -Z plate is not at the middle of the image";
  EXPECT_LT(back.g, back.r * 0.5f);

  // Facing -Z the right hand is -X, so +X is a quarter turn to the left:
  // u=0.25.
  const PhColor left = image->getPixel(64, 64);
  EXPECT_GT(left.g, 0.4f) << "the +X plate is not a quarter turn to the left";
  EXPECT_LT(left.r, left.g * 0.5f);

  // +Y is the zenith, the top of the image, wherever u is.
  const PhColor up = image->getPixel(128, 6);
  EXPECT_GT(up.b, 0.4f) << "the +Y plate is not at the top";
  EXPECT_LT(up.r, up.b * 0.5f);

  // -Y is the nadir, the bottom. Its view is the first of the second row of
  // the atlas the six are drawn in, the one a tile worked out by dividing
  // misses.
  const PhColor down = image->getPixel(128, 121);
  EXPECT_GT(down.r, 0.4f) << "the -Y plate is not at the bottom";
  EXPECT_GT(down.g, 0.4f) << "the -Y plate is not at the bottom";
  EXPECT_LT(down.b, down.r * 0.5f);
}

// A float target goes through the same chain into a deeper image, and still
// reads back as the eight-bit picture a preview expects.
TEST_F(PhPanoramicCameraRender, FloatTargetReadsBackAsTheSamePicture) {
  for (auto format :
       {PhRenderTextureFormat::RGBA16F, PhRenderTextureFormat::RGBA32F}) {
    PanoramaSceneFixture fixture(PhEnvironmentLayout::Equirectangular, 256, 128,
                                 format);

    auto image = renderPanorama(fixture);
    if (!image || !image->isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    ASSERT_EQ(image->format(), PhPixelFormat::RGBA8);
    ASSERT_EQ(image->width(), 256);

    const PhColor back = image->getPixel(128, 64);
    EXPECT_GT(back.r, 0.4f) << "the -Z plate is not at the middle of the image";
    EXPECT_LT(back.g, back.r * 0.5f);

    const PhColor up = image->getPixel(128, 6);
    EXPECT_GT(up.b, 0.4f) << "the +Y plate is not at the top";
    EXPECT_LT(up.r, up.b * 0.5f);
  }
}

// Switching the format on a target that has already been drawn into is what
// the editor does, and it must rebuild the target rather than keep drawing into
// the one it replaced.
TEST_F(PhPanoramicCameraRender, SwitchingFormatBetweenFramesRebuildsTheTarget) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::Equirectangular, 256, 128);
  if (!renderPanorama(fixture))
    GTEST_SKIP() << "offscreen render unavailable";

  for (auto format :
       {PhRenderTextureFormat::RGBA16F, PhRenderTextureFormat::RGBA32F,
        PhRenderTextureFormat::RGBA8}) {
    fixture.target->setFormat(format);
    auto image = renderPanorama(fixture);
    ASSERT_TRUE(image && image->isValid());
    EXPECT_EQ(fixture.target->colorTarget()->format(),
              format == PhRenderTextureFormat::RGBA8
                  ? PhGpuTextureFormat::RGBA8
                  : (format == PhRenderTextureFormat::RGBA16F
                         ? PhGpuTextureFormat::RGBA16F
                         : PhGpuTextureFormat::RGBA32F));

    const PhColor back = image->getPixel(128, 64);
    EXPECT_GT(back.r, 0.4f) << "the -Z plate is not at the middle of the image";
  }
}

// Resizing is recorded by the setter and only built at the next frame, so the
// target the camera holds is never pulled out from under it. Once that frame
// has run, the target and what it reads back are the new size.
TEST_F(PhPanoramicCameraRender, ResizingBetweenFramesRebuildsTheTarget) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::Equirectangular, 256, 128);
  if (!renderPanorama(fixture))
    GTEST_SKIP() << "offscreen render unavailable";

  PhGpuTexture *before = fixture.target->colorTarget();
  ASSERT_NE(before, nullptr);
  fixture.target->setSize(128, 64);
  EXPECT_EQ(fixture.target->width(), 128);
  // Still the one in effect: nothing has synced the new size yet.
  EXPECT_EQ(fixture.target->colorTarget()->width(), 256u);

  auto image = renderPanorama(fixture);
  ASSERT_TRUE(image && image->isValid());
  EXPECT_EQ(image->width(), 128);
  EXPECT_EQ(image->height(), 64);
  EXPECT_EQ(fixture.target->colorTarget()->width(), 128u);
  EXPECT_EQ(fixture.target->sceneTarget()->width(), 128u);

  const PhColor back = image->getPixel(64, 32);
  EXPECT_GT(back.r, 0.4f) << "the -Z plate is not at the middle of the image";
}

// A sampler setting only changes how the texture is read. Rebuilding the target
// for it would throw away what the camera drew -- and, from the editor's
// thread, pull it out from under the renderer.
TEST_F(PhPanoramicCameraRender, SamplerSettingsKeepTheTargetAndItsPixels) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::Equirectangular, 256, 128);
  if (!renderPanorama(fixture))
    GTEST_SKIP() << "offscreen render unavailable";

  PhGpuTexture *color = fixture.target->colorTarget();
  PhGpuSampler *linear = fixture.target->gpuSampler();
  ASSERT_NE(color, nullptr);
  ASSERT_NE(linear, nullptr);

  const PhTextureWrap wrap = fixture.target->wrapU();
  fixture.target->setMinFilter(PhTextureFilter::Nearest);
  fixture.target->setWrapU(PhTextureWrap::MirroredRepeat);

  EXPECT_EQ(fixture.target->colorTarget(), color)
      << "a sampler setting rebuilt the texture";
  PhGpuSampler *nearest = fixture.target->gpuSampler();
  ASSERT_NE(nearest, nullptr);
  EXPECT_NE(nearest, linear);

  // Read back without rendering again: what the camera drew is still there.
  auto image = fixture.target->acquireImage();
  ASSERT_TRUE(image && image->isValid());
  EXPECT_GT(image->getPixel(128, 64).r, 0.4f)
      << "the pixels did not survive a sampler change";

  // Going back hands out the sampler from before, not yet another one.
  fixture.target->setMinFilter(PhTextureFilter::Linear);
  fixture.target->setWrapU(wrap);
  EXPECT_EQ(fixture.target->gpuSampler(), linear);
}

// Domemaster puts the zenith at the centre and the horizon at the rim, and
// leaves the corners outside the disc -- those are not directions at all.
TEST_F(PhPanoramicCameraRender, DomemasterPutsTheZenithAtTheCentre) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::Domemaster, 128, 128);

  auto image = renderPanorama(fixture);
  if (!image || !image->isValid())
    GTEST_SKIP() << "offscreen render unavailable";

  const PhColor centre = image->getPixel(64, 64);
  EXPECT_GT(centre.b, 0.4f) << "the +Y plate is not at the centre";
  EXPECT_LT(centre.r, centre.b * 0.5f);

  // A corner is off the disc: it takes the background, not a direction.
  const PhColor corner = image->getPixel(3, 3);
  EXPECT_LT(corner.r + corner.g + corner.b, 0.15f)
      << "the corner outside the dome shows something";
}

// A cross is four columns by three rows with the faces in a fixed arrangement,
// and four cells that no direction maps to.
TEST_F(PhPanoramicCameraRender, CubemapCrossFillsItsCellsAndNotTheOthers) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::CubemapCross, 256, 192);

  auto image = renderPanorama(fixture);
  if (!image || !image->isValid())
    GTEST_SKIP() << "offscreen render unavailable";

  // +X is the third column of the middle row; +Y the middle of the top row.
  const PhColor plusX = image->getPixel(160, 96);
  EXPECT_GT(plusX.g, 0.4f) << "the +X plate is not in the +X cell";
  const PhColor plusY = image->getPixel(96, 32);
  EXPECT_GT(plusY.b, 0.4f) << "the +Y plate is not in the +Y cell";

  // The top-left cell is one of the four the cross leaves blank.
  const PhColor blank = image->getPixel(32, 32);
  EXPECT_LT(blank.r + blank.g + blank.b, 0.15f)
      << "a cell the cross does not cover shows something";
}

// Rendered straight into a viewer's frame, with no render texture in sight.
//
// A panoramic camera in the scene is authored to fill a texture, but a preview
// wants the picture without giving it one -- assigning a target to look at it
// would change the scene to observe it. The same six views and the same fold
// have to be reachable through the viewer's own path.
TEST_F(PhPanoramicCameraRender, RendersIntoAViewersFrameWithNoTargetTexture) {
  PanoramaSceneFixture fixture(PhEnvironmentLayout::Equirectangular, 256, 128);
  // What the scene was authored with is beside the point here: the viewer must
  // not need it, so take it away.
  fixture.camera->setTargetTexture({});

  PhScene3dRenderer renderer;
  renderer.setSize(256, 128);
  renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  // Skip on a missing GPU, fail on a broken render. Treating the two the same
  // -- skipping whenever render() says no -- would let a regression that stops
  // the panorama reaching the frame report itself as "no display here".
  if (!renderer.isReady())
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(renderer.render(fixture.scene, *fixture.camera))
      << "the panorama did not reach the viewer's frame";
  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);
  ASSERT_EQ(image->width(), 256);

  // The same three directions as the texture path, so this is the panorama and
  // not merely something drawn.
  const PhColor back = image->getPixel(128, 64);
  EXPECT_GT(back.r, 0.4f) << "the -Z plate is not at the middle of the image";
  EXPECT_LT(back.g, back.r * 0.5f);

  const PhColor left = image->getPixel(64, 64);
  EXPECT_GT(left.g, 0.4f) << "the +X plate is not a quarter turn to the left";
  EXPECT_LT(left.r, left.g * 0.5f);

  const PhColor up = image->getPixel(128, 6);
  EXPECT_GT(up.b, 0.4f) << "the +Y plate is not at the top";
  EXPECT_LT(up.r, up.b * 0.5f);
}

// The layout decides the shape it is written at, which is what a viewer sizes
// itself by. Getting this wrong stretches the picture rather than failing, so
// it is worth stating.
TEST(PhEnvironmentLayoutAspect, EachLayoutHasItsOwnShape) {
  EXPECT_FLOAT_EQ(phEnvLayoutAspect(PhEnvironmentLayout::Equirectangular),
                  2.0f);
  EXPECT_FLOAT_EQ(phEnvLayoutAspect(PhEnvironmentLayout::CubemapCross),
                  4.0f / 3.0f);
  EXPECT_FLOAT_EQ(phEnvLayoutAspect(PhEnvironmentLayout::Domemaster), 1.0f);
}

// Every layout has to say the same thing about the world, and the same as a
// plain camera does: a thing to the right of what you face is to the right of
// the picture. A 360 degree photograph is taken of the real world, so one read
// the other way round is a mirror image of the room.
TEST_F(PhPanoramicCameraRender, EveryLayoutHasTheWorldTheRightWayRound) {
  PhScene3d scene;
  auto ball = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(0.3f, 24, 16));
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto *target =
      scene.rootNode()->addChild(std::make_unique<PhNode3d>("Target"));
  // Ahead and to the right, facing -z, and up a little: looking along -z with y
  // up, the right hand is -x.
  const PhVector3f where(-2.0f, 1.0f, -4.0f);
  target->transform().setPosition(where);
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(ball));
  target->addComponent(std::move(mesh));
  auto meshRenderer = std::make_shared<PhMeshRendererComponent3d>();
  meshRenderer->setMaterialAt(0, material);
  target->addComponent(std::move(meshRenderer));
  scene.load();

  // A plain camera, as the anchor.
  {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    node->transform().lookAt(PhVector3f(0.0f, 0.0f, -1.0f));
    auto camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({320, 180});
    camera->setPerspective(90.0f, 0.1f, 100.0f);
    auto *raw = camera.get();
    node->addComponent(std::move(camera));
    PhScene3dRenderer renderer;
    renderer.setSize(320, 180);
    ASSERT_TRUE(renderer.render(scene, *raw));
    const auto picture = renderer.image();
    ASSERT_NE(picture, nullptr);
    const PhImage &image = *picture;
    double sum = 0.0, count = 0.0;
    for (int y = 0; y < image.height(); ++y)
      for (int x = 0; x < image.width(); ++x)
        if (image.getPixel(x, y).r > 0.5f) {
          sum += x;
          count += 1.0;
        }
    ASSERT_GT(count, 0.0);
    EXPECT_GT(sum / count, 160.0) << "the plain camera's right";
  }

  auto *node =
      scene.rootNode()->addChild(std::make_unique<PhNode3d>("Panorama"));
  auto panorama = std::make_shared<PhPanoramicCameraComponent3d>();
  auto *raw = panorama.get();
  node->addComponent(std::move(panorama));
  const PhVector3f wanted(where.normalized());
  for (const PhEnvironmentLayout layout :
       {PhEnvironmentLayout::Equirectangular, PhEnvironmentLayout::CubemapCross,
        PhEnvironmentLayout::Domemaster}) {
    raw->setLayout(layout);
    const int height = 512;
    const int width = static_cast<int>(static_cast<float>(height) *
                                       phEnvLayoutAspect(layout));
    PhScene3dRenderer renderer;
    renderer.setSize(width, height);
    ASSERT_TRUE(renderer.render(scene, *raw));
    const auto picture = renderer.image();
    ASSERT_NE(picture, nullptr);
    const PhImage &image = *picture;
    double sx = 0.0, sy = 0.0, count = 0.0;
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x)
        if (image.getPixel(x, y).r > 0.5f && image.getPixel(x, y).g < 0.3f) {
          sx += x + 0.5;
          sy += y + 0.5;
          count += 1.0;
        }
    ASSERT_GT(count, 4.0) << static_cast<int>(layout);
    // What the plain camera has to its right, a panorama has to the right of
    // what it faces. Both directions could agree with each other and be a
    // mirror image of the room, so this is said by itself.
    if (layout == PhEnvironmentLayout::Equirectangular)
      EXPECT_GT(sx / count, 0.5 * width);
    PhVector3f direction;
    ASSERT_TRUE(
        phEnvUvToDirection(PhVector2f(static_cast<float>(sx / count / width),
                                      static_cast<float>(sy / count / height)),
                           layout, direction));
    // What the shader wrote and what the engine reads it as agree, on the
    // truth.
    EXPECT_GT(direction.dot(wanted), 0.995f) << static_cast<int>(layout);
  }
}
