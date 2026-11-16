#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPanoramicProjectorComponent3d.hpp>

#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A panoramic projector throws in every direction instead of through a frustum,
// and its image is read by direction through the same mapping an environment is
// read with. So the thing to check is not that it lights something but where it
// lights: everywhere for a layout that covers everything, and nothing below the
// horizon for a dome.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhPanoramicProjectorRender : public ::testing::Test {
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

bool PhPanoramicProjectorRender::_engineReady = false;

// A projector at the origin and a ball standing in `direction`, with the camera
// between them looking at it.
//
// A ball rather than a plate, so nothing in the arrangement has to be turned:
// whichever way the direction points, the side of a sphere facing the projector
// faces it. Orientation is the one thing a test like this should not be quietly
// depending on. The projector itself is never turned -- which way it faces is
// what a dome's horizon is measured from.
struct DomeSceneFixture {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keepAlive;
  PhPanoramicProjectorComponent3d *projector = nullptr;

  DomeSceneFixture(PhEnvironmentLayout layout, const PhColor &imageColor,
                   const PhVector3f &direction,
                   PhPanoramicProjectorComponent3d::ShadingMode shading =
                       PhPanoramicProjectorComponent3d::ShadingMode::Light) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    const PhVector3f axis = direction.normalized();

    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeSphereGeometry(2.0f, 32, 24));
    keepAlive.push_back(mesh);
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setSpecular(0.0f);
    keepAlive.push_back(material);

    auto *ball =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Ball"));
    ball->transform().setPosition(axis * 6.0f);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
    ball->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    ball->addComponent(std::move(renderer));

    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(PhImage::createSolid(8, 8, imageColor));
    texture->prepareGpuResources();
    keepAlive.push_back(texture);

    auto *node =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    auto component = std::make_shared<PhPanoramicProjectorComponent3d>();
    component->setLayout(layout);
    component->setShadingMode(shading);
    component->setIntensity(30.0f);
    component->setRange(20.0f);
    component->setTexture(PhRef<PhTextureResource>(texture));
    projector = component.get();
    node->addComponent(std::move(component));

    // Between the projector and the ball, so what it sees is the side the
    // projector lights.
    auto *cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto cam = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(cam);
    cameraNode->transform().setPosition(axis * 1.5f);
    cameraNode->transform().lookAt(axis * 6.0f);
    cam->setResolution({512, 512});
    cam->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(cam.get());

    scene.load();
  }
};

bool sampleBall(DomeSceneFixture &fixture, PhColor &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(fixture.scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(32, 32);
  return true;
}

} // namespace

// Every direction, which is what a projector with a frustum cannot do however
// wide its angle.
TEST_F(PhPanoramicProjectorRender, EquirectangularCoversEveryDirection) {
  const PhVector3f directions[] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0},
                                   {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
  for (const auto &direction : directions) {
    DomeSceneFixture fixture(PhEnvironmentLayout::Equirectangular,
                             PhColor(1.0f, 1.0f, 1.0f, 1.0f), direction);
    PhColor ball;
    if (!sampleBall(fixture, ball))
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_GT(ball.r, 0.1f)
        << "nothing reaches the ball at (" << direction.x() << ", "
        << direction.y() << ", " << direction.z() << ")";
  }
}

// The image is what it throws, not a tint on it.
TEST_F(PhPanoramicProjectorRender, TheImageIsWhatReachesTheSurface) {
  DomeSceneFixture fixture(PhEnvironmentLayout::Equirectangular,
                           PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                           PhVector3f(1.0f, 0.0f, 0.0f));
  PhColor ball;
  if (!sampleBall(fixture, ball))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(ball.r, 0.1f) << "the red channel of the image did not arrive";
  EXPECT_LT(ball.g, ball.r * 0.5f)
      << "the ball is lit in a colour the projector is not showing";
}

// A dome throws the upper hemisphere and nothing below its horizon. Clamping
// there instead -- which is what an environment does, since it has to answer
// for every direction -- would smear the rim of the image behind it.
TEST_F(PhPanoramicProjectorRender, DomeStopsAtItsHorizon) {
  DomeSceneFixture above(PhEnvironmentLayout::Domemaster,
                         PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                         PhVector3f(0.3f, 1.0f, 0.0f));
  PhColor lit;
  if (!sampleBall(above, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(lit.r, 0.1f) << "the dome lights nothing above it";

  DomeSceneFixture below(PhEnvironmentLayout::Domemaster,
                         PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                         PhVector3f(0.3f, -1.0f, 0.0f));
  PhColor dark;
  ASSERT_TRUE(sampleBall(below, dark));
  EXPECT_LT(dark.r, lit.r * 0.25f) << "the dome throws light below its horizon";
}

// ── Decal ────────────────────────────────────────────────────────────────────

// Decal pastes the image on instead of emitting it, and a lens that covers
// everything does that in every direction too. The decal pass carries a
// frustum's clip coordinates for an ordinary projector; for this one the same
// interpolant is the point in the projector's own frame, and the layout says
// where that direction lands.
TEST_F(PhPanoramicProjectorRender, DecalCoversEveryDirection) {
  const PhVector3f directions[] = {{0, 0, -1}, {0, 0, 1}, {1, 0, 0},
                                   {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}};
  for (const auto &direction : directions) {
    DomeSceneFixture fixture(
        PhEnvironmentLayout::Equirectangular, PhColor(1.0f, 0.0f, 0.0f, 1.0f),
        direction, PhPanoramicProjectorComponent3d::ShadingMode::Decal);
    PhColor ball;
    if (!sampleBall(fixture, ball))
      GTEST_SKIP() << "offscreen render unavailable";
    // The scene has no light of its own, so a lit ball would be the fallback
    // headlight in white. The decal is what makes this red.
    EXPECT_GT(ball.r, 0.3f)
        << "the decal did not reach (" << direction.x() << ", " << direction.y()
        << ", " << direction.z() << ")";
    EXPECT_LT(ball.g, ball.r * 0.5f)
        << "the ball is white at (" << direction.x() << ", " << direction.y()
        << ", " << direction.z() << "), so this is the headlight and not the "
        << "decal";
  }
}

// And a dome decal stops at its horizon, the same as a dome that emits.
TEST_F(PhPanoramicProjectorRender, DomeDecalStopsAtItsHorizon) {
  DomeSceneFixture above(PhEnvironmentLayout::Domemaster,
                         PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                         PhVector3f(0.3f, 1.0f, 0.0f),
                         PhPanoramicProjectorComponent3d::ShadingMode::Decal);
  PhColor painted;
  if (!sampleBall(above, painted))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(painted.r, 0.3f) << "the dome decal painted nothing above it";
  ASSERT_LT(painted.g, painted.r * 0.5f);

  DomeSceneFixture below(PhEnvironmentLayout::Domemaster,
                         PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                         PhVector3f(0.3f, -1.0f, 0.0f),
                         PhPanoramicProjectorComponent3d::ShadingMode::Decal);
  PhColor clean;
  ASSERT_TRUE(sampleBall(below, clean));
  // Below the horizon the ball keeps whatever lit it -- the headlight, which is
  // white -- rather than taking the decal's red.
  EXPECT_GT(clean.g, clean.r * 0.5f)
      << "the dome decal painted below its horizon";
}
