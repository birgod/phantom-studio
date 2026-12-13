#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <memory>

#include <gtest/gtest.h>

// The environment is the scene's surroundings: what shows behind the geometry,
// and the light arriving from every direction no light source accounts for.
// These render it for real and read the pixels back, because the prefilter runs
// entirely on the GPU -- nothing about whether a convolution produced the right
// irradiance is visible from the CPU.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhEnvironmentRender : public ::testing::Test {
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

bool PhEnvironmentRender::_engineReady = false;

std::shared_ptr<PhImageTextureResource> solidTexture(const PhColor &color) {
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(PhImage::createSolid(64, 32, color));
  texture->prepareGpuResources();
  return texture;
}

// An image whose upper half and lower half differ, so a test can tell which
// direction a sample came from. In an equirectangular map v=0 is the zenith.
std::shared_ptr<PhImageTextureResource>
skyGroundTexture(const PhColor &sky, const PhColor &ground) {
  auto image = std::make_shared<PhImage>(64, 32, PhImage::Format::RGBA8);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x)
      image->setPixel(x, y, y < 16 ? sky : ground);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  return texture;
}

struct EnvSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> sphere;
  std::shared_ptr<PhPbrMaterial3dResource> material;
  PhEnvironmentComponent3d *environment = nullptr;
  std::shared_ptr<PhImageTextureResource> texture;

  // A sphere is what shows an environment: every direction of its surface reads
  // a different part of the map.
  explicit EnvSceneFixture(bool withGeometry = true) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    if (withGeometry) {
      sphere = std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeSphereGeometry(1.5f, 48, 32));
      material = std::make_shared<PhPbrMaterial3dResource>();
      material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      material->setSpecularRoughness(1.0f);

      auto *node =
          scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Sphere"));
      auto meshComp = std::make_shared<PhMeshComponent3d>();
      meshComp->setMesh(PhRef<PhMesh3dResource>(sphere));
      node->addComponent(std::move(meshComp));
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, material);
      node->addComponent(std::move(renderer));
    }

    auto *envNode = scene.getRootNode()->addChild(
        std::make_unique<PhNode3d>("Environment"));
    auto env = std::make_shared<PhEnvironmentComponent3d>();
    // These read compositing arithmetic, not a look. Grading belongs to the
    // scene now, so "ungraded" is said here rather than to the renderer.
    env->setToneMapping(PhToneMapping::None);
    environment = env.get();
    envNode->addComponent(std::move(env));

    auto *cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 0.0f, 6.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  void use(std::shared_ptr<PhImageTextureResource> t) {
    texture = std::move(t);
    environment->setTexture(PhRef<PhTextureResource>(texture));
  }
};

// Renders and returns the pixel at (x, y) of a 64x64 image.
bool renderPixel(PhScene3d &scene, int x, int y, PhColor &out) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  // Reading colours, so no grade in the way.
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(x, y);
  return true;
}

} // namespace

// ── Editor surface ───────────────────────────────────────────────────────────

// The panel offers a dropdown when a property resolves to a registered enum,
// either because its own type is one or because metadata names one. `layout`
// takes the first route -- it is declared as the enum itself -- so unlike
// LightComponent3d's lightType it needs no metadata. Both end up as dropdowns;
// what differs is that this one also serializes as the name rather than the
// number. Needs no GPU, so it is a plain TEST.
TEST(PhEnvironmentReflection, LayoutIsExposedAsAnEnum) {
  auto *type = PhTypeRegistry::getTypeByName("EnvironmentComponent3d");
  ASSERT_NE(type, nullptr);
  auto *property = type->getProperty("layout");
  ASSERT_NE(property, nullptr);

  auto *propertyType = property->getType();
  ASSERT_NE(propertyType, nullptr);
  ASSERT_TRUE(propertyType->isEnum())
      << "the panel would render layout as a number field";

  auto *enumInfo = propertyType->getEnumInfo();
  ASSERT_NE(enumInfo, nullptr);
  EXPECT_EQ(enumInfo->fromString("Equirectangular"),
            static_cast<int64_t>(PhEnvironmentLayout::Equirectangular));
  EXPECT_EQ(enumInfo->fromString("CubemapCross"),
            static_cast<int64_t>(PhEnvironmentLayout::CubemapCross));
  EXPECT_EQ(enumInfo->fromString("Domemaster"),
            static_cast<int64_t>(PhEnvironmentLayout::Domemaster));
}

// ── Background ───────────────────────────────────────────────────────────────

// With no geometry in the way, a corner pixel is pure environment.
TEST_F(PhEnvironmentRender, BackgroundFillsTheFrame) {
  EnvSceneFixture fixture(false);
  fixture.use(solidTexture(PhColor(0.2f, 0.4f, 0.8f, 1.0f)));

  PhColor corner;
  if (!renderPixel(fixture.scene, 2, 2, corner))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_NEAR(corner.r, 0.2f, 0.03f);
  EXPECT_NEAR(corner.g, 0.4f, 0.03f);
  EXPECT_NEAR(corner.b, 0.8f, 0.03f);
}

// showBackground off keeps the environment out of the backdrop while it still
// lights the scene -- a product shot on a plain background.
TEST_F(PhEnvironmentRender, BackgroundCanBeHiddenWithoutLosingTheLighting) {
  EnvSceneFixture fixture;
  fixture.use(solidTexture(PhColor(0.9f, 0.9f, 0.9f, 1.0f)));
  fixture.environment->setShowBackground(false);

  PhColor corner;
  if (!renderPixel(fixture.scene, 2, 2, corner))
    GTEST_SKIP() << "offscreen render unavailable";
  // Backdrop is the clear colour again.
  EXPECT_LT(corner.r, 0.05f);

  // The sphere in the middle is still lit by it.
  PhColor center;
  ASSERT_TRUE(renderPixel(fixture.scene, 32, 32, center));
  EXPECT_GT(center.r, 0.2f);
}

// The camera looks along -Z, so the background it sees is the middle of an
// equirectangular map: v=0.5 is the horizon, not a pole.
TEST_F(PhEnvironmentRender, EquirectangularPutsTheHorizonAtTheCameraAxis) {
  EnvSceneFixture fixture(false);
  fixture.use(skyGroundTexture(PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                               PhColor(0.0f, 0.0f, 1.0f, 1.0f)));

  // Top of the frame looks up: the sky half.
  PhColor top;
  if (!renderPixel(fixture.scene, 32, 2, top))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(top.r, 0.5f);
  EXPECT_LT(top.b, 0.3f);

  // Bottom looks down: the ground half.
  PhColor bottom;
  ASSERT_TRUE(renderPixel(fixture.scene, 32, 61, bottom));
  EXPECT_GT(bottom.b, 0.5f);
  EXPECT_LT(bottom.r, 0.3f);
}

// Rotation turns the sky about the world up axis. A half turn swaps what is
// ahead for what was behind.
TEST_F(PhEnvironmentRender, RotationTurnsTheSky) {
  auto sample = [](float degrees, PhColor &out) {
    EnvSceneFixture fixture(false);
    // A red band centred on u=0.5, green outside it. The camera looks along -Z,
    // which is exactly u=0.5, so the sampled pixel sits in the middle of the
    // red band before the turn and in the middle of the green one after -- as
    // far from either edge as the image allows.
    auto image = std::make_shared<PhImage>(64, 32, PhImage::Format::RGBA8);
    for (int y = 0; y < 32; ++y)
      for (int x = 0; x < 64; ++x)
        image->setPixel(x, y,
                        (x >= 16 && x < 48) ? PhColor(1.0f, 0.0f, 0.0f, 1.0f)
                                            : PhColor(0.0f, 1.0f, 0.0f, 1.0f));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    fixture.texture = texture;
    fixture.environment->setTexture(PhRef<PhTextureResource>(texture));
    fixture.environment->setRotation(degrees);
    return renderPixel(fixture.scene, 32, 32, out);
  };

  PhColor straight;
  if (!sample(0.0f, straight))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor turned;
  ASSERT_TRUE(sample(180.0f, turned));

  // Whichever half was ahead, the other one is now.
  EXPECT_GT(std::abs(straight.r - turned.r), 0.4f);
}

// The editor viewport renders through renderEditor(), not render(), and that is
// the path a person actually looks at. It draws the grid and the gizmos on top,
// so it is a different code path start to finish -- worth pinning separately
// rather than assuming the runtime path covers it.
TEST_F(PhEnvironmentRender, BackgroundShowsInTheEditorViewport) {
  EnvSceneFixture fixture(false);
  fixture.use(solidTexture(PhColor(0.2f, 0.4f, 0.8f, 1.0f)));

  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setFxaaEnabled(false);

  auto *camera = fixture.scene.getRuntimeCamera();
  ASSERT_NE(camera, nullptr);
  const std::vector<PhNode3d *> nothingSelected;
  if (!renderer.renderEditor(fixture.scene, *camera, nothingSelected))
    GTEST_SKIP() << "offscreen render unavailable";

  const PhImage *image = renderer.image();
  ASSERT_NE(image, nullptr);
  const PhColor corner = image->getPixel(2, 2);
  EXPECT_NEAR(corner.r, 0.2f, 0.03f);
  EXPECT_NEAR(corner.g, 0.4f, 0.03f);
  EXPECT_NEAR(corner.b, 0.8f, 0.03f);
}

// A video or a webcam as the environment is a different image every frame. A
// stopped scene renders on demand, so unless the scene reports that it holds
// live content those frames never reach the viewport -- the environment would
// freeze on whatever it convolved first.
TEST_F(PhEnvironmentRender, LiveEnvironmentKeepsTheSceneRendering) {
  EnvSceneFixture fixture(false);
  fixture.scene.load();

  // A still image is not live: a scene holding one still renders on demand.
  fixture.use(solidTexture(PhColor(0.5f, 0.5f, 0.5f, 1.0f)));
  EXPECT_FALSE(fixture.scene.hasLiveContent());

  // Stands in for a video or webcam without needing either present.
  struct StreamingTexture : PhImageTextureResource {
    bool isLive() const override { return true; }
  };
  auto streaming = std::make_shared<StreamingTexture>();
  streaming->setImage(PhImage::createSolid(64, 32, PhColor::White));
  streaming->prepareGpuResources();
  fixture.environment->setTexture(PhRef<PhTextureResource>(streaming));

  EXPECT_TRUE(fixture.scene.hasLiveContent());
}

// The path a person actually takes: open a scene in the editor -- loaded, not
// started -- and assign a texture asset to the environment. Nothing calls
// prepareGpuResources() by hand there, so the component has to make its own
// source resident, exactly as the projector component does.
//
// The other tests in this file prepare their textures explicitly, which meant
// they passed whether or not the component ever activated its reference. This
// one does not, so it fails if it does not.
TEST_F(PhEnvironmentRender, EnvironmentWorksInALoadedButStoppedScene) {
  EnvSceneFixture fixture(false);
  fixture.scene.load();

  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(
      PhImage::createSolid(64, 32, PhColor(0.2f, 0.4f, 0.8f, 1.0f)));
  fixture.texture = texture;
  fixture.environment->setTexture(PhRef<PhTextureResource>(texture));

  PhColor corner;
  if (!renderPixel(fixture.scene, 2, 2, corner))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_NEAR(corner.r, 0.2f, 0.03f);
  EXPECT_NEAR(corner.g, 0.4f, 0.03f);
  EXPECT_NEAR(corner.b, 0.8f, 0.03f);
}

// ── Image-based lighting ─────────────────────────────────────────────────────

// The point of the whole phase: an environment lights the geometry, with no
// light source in the scene at all.
TEST_F(PhEnvironmentRender, EnvironmentLightsGeometryWithNoLights) {
  EnvSceneFixture fixture;
  fixture.environment->setShowBackground(false);
  fixture.use(solidTexture(PhColor(0.8f, 0.2f, 0.2f, 1.0f)));

  PhColor lit;
  if (!renderPixel(fixture.scene, 32, 32, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  // Red environment, white sphere, so the sphere reads red.
  EXPECT_GT(lit.r, 0.25f);
  EXPECT_GT(lit.r, lit.g + 0.1f);
  EXPECT_GT(lit.r, lit.b + 0.1f);
}

// lightingIntensity scales what the environment contributes to surfaces without
// touching how bright it is drawn as a backdrop.
TEST_F(PhEnvironmentRender, LightingIntensityScalesTheContribution) {
  auto sample = [](float intensity, PhColor &out) {
    EnvSceneFixture fixture;
    fixture.environment->setShowBackground(false);
    fixture.use(solidTexture(PhColor(0.6f, 0.6f, 0.6f, 1.0f)));
    fixture.environment->setLightingIntensity(intensity);
    return renderPixel(fixture.scene, 32, 32, out);
  };

  PhColor dim;
  if (!sample(0.2f, dim))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor bright;
  ASSERT_TRUE(sample(2.0f, bright));

  EXPECT_GT(bright.r, dim.r + 0.1f);
}

// The irradiance map is a convolution, not a copy: a surface facing up must
// pick up the sky and a surface facing down the ground, which is the whole
// reason to prefilter by direction rather than take an average.
TEST_F(PhEnvironmentRender, IrradianceFollowsTheSurfaceNormal) {
  EnvSceneFixture fixture;
  fixture.environment->setShowBackground(false);
  fixture.use(skyGroundTexture(PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                               PhColor(0.0f, 0.0f, 1.0f, 1.0f)));

  // The sphere covers y 18..46 of the frame, so these are its upper and lower
  // faces rather than the empty background beside it.
  PhColor top;
  if (!renderPixel(fixture.scene, 32, 22, top))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor bottom;
  ASSERT_TRUE(renderPixel(fixture.scene, 32, 42, bottom));

  EXPECT_GT(top.r, top.b);
  EXPECT_GT(bottom.b, bottom.r);
}

// The reported symptom, as a test: reflections are wrong when a scene is first
// opened, and re-setting the environment's layout -- which re-runs the
// prefilter -- puts them right. So the first convolution differs from the
// second, and this asserts they must agree.
//
// It needs a *detailed* environment to see anything. Every other test here uses
// a solid or two-band image, and a badly convolved solid colour comes out the
// same colour, which is why they all passed while the real thing was visibly
// wrong.
TEST_F(PhEnvironmentRender, FirstPrefilterMatchesASubsequentOne) {
  EnvSceneFixture fixture;
  fixture.environment->setShowBackground(false);
  // Mirror-smooth, so the reflection reads mip 0 and any error is undiluted.
  fixture.material->setSpecularRoughness(0.0f);
  fixture.material->setBaseMetalness(1.0f);

  // A checker: detail in every direction, so a wrong convolution cannot happen
  // to look right.
  auto image = std::make_shared<PhImage>(64, 32, PhImage::Format::RGBA8);
  for (int y = 0; y < 32; ++y)
    for (int x = 0; x < 64; ++x) {
      const bool on = ((x / 4) + (y / 4)) % 2 == 0;
      image->setPixel(x, y,
                      on ? PhColor(1.0f, 0.3f, 0.1f, 1.0f)
                         : PhColor(0.1f, 0.3f, 1.0f, 1.0f));
    }
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  fixture.texture = texture;
  fixture.environment->setTexture(PhRef<PhTextureResource>(texture));

  // Sample a spread of points across the sphere, not one: a single pixel could
  // agree by luck.
  const std::vector<std::pair<int, int>> samples = {
      {32, 24}, {26, 32}, {38, 32}, {32, 40}, {28, 28}, {36, 36}};

  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setFxaaEnabled(false);

  if (!renderer.render(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  std::vector<PhColor> first;
  for (auto [x, y] : samples)
    first.push_back(renderer.image()->getPixel(x, y));

  // What re-selecting the layout in the editor does.
  fixture.environment->map().markDirty();
  ASSERT_TRUE(renderer.render(fixture.scene));

  for (size_t i = 0; i < samples.size(); ++i) {
    const PhColor again =
        renderer.image()->getPixel(samples[i].first, samples[i].second);
    EXPECT_NEAR(first[i].r, again.r, 0.02f) << "sample " << i;
    EXPECT_NEAR(first[i].g, again.g, 0.02f) << "sample " << i;
    EXPECT_NEAR(first[i].b, again.b, 0.02f) << "sample " << i;
  }
}

// The same texture resource can change what it holds: an asset finishing its
// load, a reload from disk, a video frame, a camera. The prefiltered maps
// describe the pixels they were convolved from, so when those change the
// convolution has to be redone -- and the map cannot tell by looking at the
// resource pointer, which has not moved.
TEST_F(PhEnvironmentRender, SourceContentChangeReconvolves) {
  EnvSceneFixture fixture(false);

  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(
      PhImage::createSolid(64, 32, PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  texture->prepareGpuResources();
  fixture.texture = texture;
  fixture.environment->setTexture(PhRef<PhTextureResource>(texture));
  fixture.environment->setShowBackground(false);

  // Read the irradiance through a lit surface rather than the backdrop, since
  // the backdrop samples the source directly and would pass regardless.
  auto *sphereNode = fixture.scene.getRootNode()->addChild(
      std::make_unique<PhNode3d>("Sphere"));
  auto sphere = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(1.5f, 48, 32));
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setSpecularRoughness(1.0f);
  auto meshComp = std::make_shared<PhMeshComponent3d>();
  meshComp->setMesh(PhRef<PhMesh3dResource>(sphere));
  sphereNode->addComponent(std::move(meshComp));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, material);
  sphereNode->addComponent(std::move(renderer));

  PhColor red;
  if (!renderPixel(fixture.scene, 32, 32, red))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(red.r, red.b + 0.05f) << "the red environment did not light it";

  // Same resource, different pixels.
  texture->setImage(
      PhImage::createSolid(64, 32, PhColor(0.0f, 0.0f, 1.0f, 1.0f)));
  texture->prepareGpuResources();

  PhColor blue;
  ASSERT_TRUE(renderPixel(fixture.scene, 32, 32, blue));
  EXPECT_GT(blue.b, blue.r + 0.05f) << "the environment still reflects the "
                                       "pixels it was first convolved from";
}

// The prefiltered maps must not be handed to a material until they have
// actually been convolved. The textures are created before the pipelines that
// fill them, so between those two moments they exist and hold whatever the GPU
// had in that memory -- and a material that samples them then shows it:
// randomly black, occasionally a scatter of colour.
//
// The background is unaffected because it samples the source image directly,
// which is why the symptom is reflections only.
TEST_F(PhEnvironmentRender, MapsAreNotExposedBeforeTheyAreConvolved) {
  EnvSceneFixture fixture(false);
  fixture.use(solidTexture(PhColor(0.5f, 0.5f, 0.5f, 1.0f)));

  // Nothing has rendered yet, so nothing has been convolved.
  PhEnvironmentRenderData data;
  ASSERT_TRUE(fixture.environment->getRenderData(data))
      << "the source itself is ready, so the backdrop can still draw";
  EXPECT_EQ(data.irradiance, nullptr)
      << "an unconvolved map was offered to the shading path";
  EXPECT_EQ(data.reflection, nullptr)
      << "an unconvolved map was offered to the shading path";

  // After a render they are real.
  PhColor ignored;
  if (!renderPixel(fixture.scene, 32, 32, ignored))
    GTEST_SKIP() << "offscreen render unavailable";

  PhEnvironmentRenderData afterRender;
  ASSERT_TRUE(fixture.environment->getRenderData(afterRender));
  EXPECT_NE(afterRender.irradiance, nullptr);
  EXPECT_NE(afterRender.reflection, nullptr);
}

// ── Layouts ──────────────────────────────────────────────────────────────────

// Every layout has to be reachable and has to sample something. A layout that
// silently produced black would look exactly like a missing texture.
TEST_F(PhEnvironmentRender, EveryLayoutSamplesTheSource) {
  auto sample = [](PhEnvironmentLayout layout, PhColor &out) {
    EnvSceneFixture fixture(false);
    fixture.use(solidTexture(PhColor(0.3f, 0.6f, 0.9f, 1.0f)));
    fixture.environment->setLayout(layout);
    return renderPixel(fixture.scene, 32, 32, out);
  };

  for (auto layout :
       {PhEnvironmentLayout::Equirectangular, PhEnvironmentLayout::CubemapCross,
        PhEnvironmentLayout::Domemaster}) {
    PhColor center;
    if (!sample(layout, center))
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_NEAR(center.r, 0.3f, 0.05f) << "layout " << static_cast<int>(layout);
    EXPECT_NEAR(center.g, 0.6f, 0.05f) << "layout " << static_cast<int>(layout);
    EXPECT_NEAR(center.b, 0.9f, 0.05f) << "layout " << static_cast<int>(layout);
  }
}

// ── Absence ──────────────────────────────────────────────────────────────────

// A scene with no environment must render exactly as it did before there was
// such a thing, falling back to the flat ambient colour.
TEST_F(PhEnvironmentRender, NoEnvironmentFallsBackToAmbient) {
  EnvSceneFixture fixture;
  fixture.scene.setAmbientLight(PhColor(0.0f, 0.5f, 0.0f, 1.0f));
  // No texture assigned, so the component contributes nothing.

  PhColor center;
  if (!renderPixel(fixture.scene, 32, 32, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.g, center.r + 0.05f);
  EXPECT_GT(center.g, center.b + 0.05f);
}
