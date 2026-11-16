#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhQuaternion.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <unordered_map>
#include <vector>

#include <gtest/gtest.h>

// A projector set to Light is a light: it emits into the scene through the same
// path a lamp does. That is not a detail of the implementation -- it decides
// what two overlapping projectors do, which is the whole premise of edge
// blending, and it is the difference from pasting the image on.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhProjectorLightRender : public ::testing::Test {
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

bool PhProjectorLightRender::_engineReady = false;

// A white floor with nothing else lighting it, seen from straight above, so
// every lit pixel came from a projector.
struct ProjectorSceneFixture {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keepAlive;

  ProjectorSceneFixture() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(20.0f, 20.0f));
    keepAlive.push_back(mesh);
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setSpecular(0.0f);
    keepAlive.push_back(material);

    auto *floor =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Floor"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
    floor->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    floor->addComponent(std::move(renderer));

    auto *cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 9.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  // Straight down at the floor's middle, offset a hair so the view matrix is
  // not degenerate.
  // Well under what saturates the frame: two of these have to be measurably
  // brighter than one, and a clipped pixel says nothing about a sum.
  static constexpr float LightIntensity = 3.0f;

  PhProjectorComponent3d *addProjector(const PhColor &imageColor,
                                       float intensity) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(PhImage::createSolid(8, 8, imageColor));
    texture->prepareGpuResources();
    keepAlive.push_back(texture);

    auto *node =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    node->transform().setPosition({0.0f, 4.0f, 0.01f});
    node->transform().lookAt(PhVector3f::Zero());

    auto projector = std::make_shared<PhProjectorComponent3d>();
    projector->setPerspective(50.0f, 0.1f, 40.0f);
    projector->setIntensity(intensity);
    projector->setTexture(PhRef<PhTextureResource>(texture));
    auto *raw = projector.get();
    node->addComponent(std::move(projector));
    return raw;
  }
};

// The middle of the frame is the floor the projectors are aimed at; the corner
// is floor well outside their frustum. Both are needed, because a scene with no
// light in it is lit from the camera instead -- so "the floor is bright" is
// never on its own evidence that a projector did it.
bool sampleFloor(PhScene3d &scene, PhColor &centre, PhColor &corner) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  centre = image->getPixel(32, 32);
  corner = image->getPixel(4, 4);
  return true;
}

bool sampleCentre(PhScene3d &scene, PhColor &out) {
  PhColor corner;
  return sampleFloor(scene, out, corner);
}

} // namespace

// It lights at all: a projector in Light mode reaches the floor with no lamp in
// the scene.
TEST_F(PhProjectorLightRender, ProjectorInLightModeLightsWhereItPoints) {
  ProjectorSceneFixture fixture;
  fixture.addProjector(PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                       ProjectorSceneFixture::LightIntensity);

  PhColor centre;
  PhColor corner;
  if (!sampleFloor(fixture.scene, centre, corner))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(centre.r, 0.1f) << "the projector lit nothing";
  // Outside the frustum there is nothing to light this floor. Were the
  // projector contributing no light at all, the scene would have none, and the
  // fallback headlight would light the corner as brightly as the middle.
  EXPECT_LT(corner.r, centre.r * 0.5f)
      << "the floor is lit outside the projector's frustum, so something other "
         "than the projector is lighting it";
}

// The image is what it emits, not a tint on it: a projector showing red puts
// red on a white floor and leaves the other channels alone.
TEST_F(PhProjectorLightRender, TheImageIsWhatReachesTheSurface) {
  ProjectorSceneFixture fixture;
  fixture.addProjector(PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                       ProjectorSceneFixture::LightIntensity);

  PhColor centre;
  if (!sampleCentre(fixture.scene, centre))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(centre.r, 0.1f) << "the red channel of the image did not arrive";
  EXPECT_LT(centre.g, centre.r * 0.5f)
      << "the floor is lit in a colour the projector is not showing";
}

// Two projectors on the same spot are brighter than one. This is the property
// edge blending is built on -- overlapping outputs sum, and the blend ramps are
// shaped so the sum comes back to uniform. Pasting the image on instead would
// make the second projector replace the first and leave nothing to blend.
TEST_F(PhProjectorLightRender, OverlappingProjectorsAddUp) {
  ProjectorSceneFixture single;
  single.addProjector(PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                      ProjectorSceneFixture::LightIntensity);

  PhColor one;
  if (!sampleCentre(single.scene, one))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(one.r, 0.05f) << "the single projector lit nothing to compare with";
  ASSERT_LT(one.r, 0.85f)
      << "one projector already saturates; a sum cannot show";

  ProjectorSceneFixture doubled;
  doubled.addProjector(PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                       ProjectorSceneFixture::LightIntensity);
  doubled.addProjector(PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                       ProjectorSceneFixture::LightIntensity);

  PhColor two;
  ASSERT_TRUE(sampleCentre(doubled.scene, two));

  EXPECT_GT(two.r, one.r * 1.2f)
      << "a second projector on the same spot added nothing";
}

// Light falls off; a decal does not. Moving the projector back dims what it
// covers, which is what makes a placement in the room mean something.
TEST_F(PhProjectorLightRender, LightModeFallsOffWithDistance) {
  ProjectorSceneFixture fixture;
  auto *projector = fixture.addProjector(PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                                         ProjectorSceneFixture::LightIntensity);

  PhColor near;
  if (!sampleCentre(fixture.scene, near))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(near.r, 0.05f);

  auto *node = projector->getNode();
  ASSERT_NE(node, nullptr);
  node->transform().setPosition({0.0f, 12.0f, 0.01f});
  node->transform().lookAt(PhVector3f::Zero());

  PhColor far;
  ASSERT_TRUE(sampleCentre(fixture.scene, far));
  EXPECT_LT(far.r, near.r) << "distance did not dim the projected light";
}

// Decal mode is still there and still ignores the lighting: the same scene with
// no lamp shows the image at full strength, which is the point of it.
TEST_F(PhProjectorLightRender, DecalModeIgnoresTheLighting) {
  ProjectorSceneFixture fixture;
  auto *projector = fixture.addProjector(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1.0f);
  projector->setShadingMode(PhProjectorComponent3d::ShadingMode::Decal);

  PhColor centre;
  if (!sampleCentre(fixture.scene, centre))
    GTEST_SKIP() << "offscreen render unavailable";

  // The image's own value, not whatever the lighting left. The scene has no
  // light source, so it is lit from the camera in white -- the decal is what
  // makes this patch red.
  EXPECT_GT(centre.r, 0.5f) << "the decal is not showing its own image";
  EXPECT_LT(centre.g, centre.r * 0.5f)
      << "the patch is white, so this is the fallback headlight and not the "
         "decal";
}
