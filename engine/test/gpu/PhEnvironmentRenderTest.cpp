#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <math/PhHalf.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhEnvironmentMap.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhEnvironmentComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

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
          scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sphere"));
      auto meshComp = std::make_shared<PhMeshComponent3d>();
      meshComp->setMesh(PhRef<PhMesh3dResource>(sphere));
      node->addComponent(std::move(meshComp));
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, material);
      node->addComponent(std::move(renderer));
    }

    auto *envNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Environment"));
    auto env = std::make_shared<PhEnvironmentComponent3d>();
    // These read compositing arithmetic, not a look. Grading belongs to the
    // scene now, so "ungraded" is said here rather than to the renderer.
    env->setToneMapping(PhToneMapping::None);
    environment = env.get();
    envNode->addComponent(std::move(env));

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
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
  auto *type = PhTypeRegistry::findType("EnvironmentComponent3d");
  ASSERT_NE(type, nullptr);
  auto *property = type->findProperty("layout");
  ASSERT_NE(property, nullptr);

  auto *propertyType = property->type();
  ASSERT_NE(propertyType, nullptr);
  ASSERT_TRUE(propertyType->isEnum())
      << "the panel would render layout as a number field";

  auto *enumInfo = propertyType->enumInfo();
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

// A picture is repeated past its edges, but there is nothing past a pole: the
// ground is not in the sky straight above.
TEST_F(PhEnvironmentRender, OnePoleIsNotInTheOther) {
  EnvSceneFixture fixture(false);
  fixture.use(skyGroundTexture(PhColor(1.0f, 0.0f, 0.0f, 1.0f),
                               PhColor(0.0f, 0.0f, 1.0f, 1.0f)));
  auto *eye = fixture.scene.rootNode()->findChild("Camera");
  ASSERT_TRUE(eye);
  for (const float up : {1.0f, -1.0f}) {
    SCOPED_TRACE(up);
    eye->transform().lookAt(eye->transform().position() +
                            PhVector3f(0.0f, up, 0.001f));
    PhColor middle;
    if (!renderPixel(fixture.scene, 32, 32, middle))
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_NEAR(middle.r, up > 0.0f ? 1.0f : 0.0f, 0.03f);
    EXPECT_NEAR(middle.b, up > 0.0f ? 0.0f : 1.0f, 0.03f);
  }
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

  auto *camera = fixture.scene.runtimeCamera();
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
  auto *sphereNode =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Sphere"));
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

// ── A picture of light ───────────────────────────────────────────────────────

namespace {

struct Sun {
  std::shared_ptr<PhImageTextureResource> texture;
  PhVector3f direction;
  float light = 0.0f; // of all of it: its brightness times how much sky it is
};

// The sun as a photographed sky has it, half a degree wide and nearly as bright
// as a half goes, in one that is black but for it: a few of two million pixels.
// Or as much light from a disc of another size, so many degrees from its middle
// to its edge.
Sun sunAt(float height, float size = 0.27f) {
  constexpr int kWidth = 2048, kHeight = 1024;
  const float kBright = 50000.0f * (0.27f * 0.27f) / (size * size);
  constexpr float kPi = std::numbers::pi_v<float>;
  Sun sun;
  const float up = height * kPi / 180.0f;
  sun.direction = {std::cos(up) * 0.6f, std::sin(up), std::cos(up) * -0.8f};
  auto image =
      std::make_shared<PhImage>(kWidth, kHeight, PhPixelFormat::RGBA16F);
  image->setColorSpace({.transfer = PhColorTransfer::Linear});
  auto *halves = reinterpret_cast<uint16_t *>(image->data());
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const PhVector2f uv((x + 0.5f) / kWidth, (y + 0.5f) / kHeight);
      PhVector3f direction;
      phEnvUvToDirection(uv, PhEnvironmentLayout::Equirectangular, direction);
      const bool lit =
          direction.dot(sun.direction) > std::cos(size * kPi / 180.0f);
      uint16_t *p = halves + (size_t(y) * kWidth + x) * 4;
      p[0] = p[1] = p[2] = phFloatToHalf(lit ? kBright : 0.0f);
      p[3] = phFloatToHalf(1.0f);
      if (lit)
        sun.light += kBright * std::sin(uv.y() * kPi) * (kPi / kHeight) *
                     (2.0f * kPi / kWidth);
    }
  sun.texture = std::make_shared<PhImageTextureResource>();
  sun.texture->setImage(image);
  sun.texture->prepareGpuResources();
  return sun;
}

// The red of a map of light.
std::vector<float> redOf(PhGpuTexture &texture) {
  auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
  std::vector<uint16_t> raw(size_t(texture.width()) * texture.height() * 4);
  auto commands = device->acquireCommandBuffer();
  if (!commands || !texture.download(*commands, raw.data()))
    return {};
  std::vector<float> red(raw.size() / 4);
  for (size_t i = 0; i < red.size(); ++i)
    red[i] = phHalfToFloat(raw[i * 4]);
  return red;
}

} // namespace

// All of a sky's light can be in a few of its pixels. Every surface has to get
// it, each as much as it faces the sun -- not those whose samples happen to
// hit.
TEST_F(PhEnvironmentRender, ASmallSunLightsEverySurfaceAsMuchAsItFacesIt) {
  for (const float height : {5.0f, 45.0f, 80.0f}) {
    const Sun sun = sunAt(height);
    PhEnvironmentMap map;
    if (!map.update(*sun.texture, PhEnvironmentLayout::Equirectangular))
      GTEST_SKIP() << "no GPU";
    const int width = int(map.irradiance()->width());
    const int rows = int(map.irradiance()->height());
    const auto light = redOf(*map.irradiance());
    ASSERT_FALSE(light.empty());
    const float full = sun.light / std::numbers::pi_v<float>;
    float worst = 0.0f;
    for (int y = 0; y < rows; ++y)
      for (int x = 0; x < width; ++x) {
        PhVector3f normal;
        phEnvUvToDirection(PhVector2f((x + 0.5f) / width, (y + 0.5f) / rows),
                           PhEnvironmentLayout::Equirectangular, normal);
        const float facing = std::max(normal.dot(sun.direction), 0.0f);
        worst = std::max(
            worst, std::abs(light[size_t(y) * width + x] / full - facing));
      }
    EXPECT_LT(worst, 0.04f) << "the sun " << height << " degrees up";
  }
}

// A rough surface's reflection of the sun is so wide that the sun's own size
// makes no difference to it: as much light from a disc fifteen times as wide
// looks the same. It did not where some of the samples hit the sun by chance.
TEST_F(PhEnvironmentRender, ARoughReflectionOfASmallSunHasAllOfItsLight) {
  for (const float roughness : {0.5f, 0.75f, 1.0f}) {
    std::vector<std::vector<float>> pictures;
    for (const float size : {0.27f, 4.0f}) {
      EnvSceneFixture fixture;
      fixture.environment->setShowBackground(false);
      fixture.material->setBaseMetalness(1.0f);
      fixture.material->setSpecularRoughness(roughness);
      Sun sun = sunAt(35.0f, size);
      // In front of the ball, where the camera sees it reflected.
      fixture.environment->setRotation(150.0f);
      // A scene without a light gets one at the camera: here is one, dark.
      auto light = std::make_shared<PhLightComponent3d>();
      light->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
      fixture.scene.rootNode()
          ->addChild(std::make_unique<PhNode3d>("Dark"))
          ->addComponent(std::move(light));
      // A lobe twice as rough is some sixteen times as dim.
      fixture.environment->setLightingIntensity(0.6f *
                                                std::pow(roughness, 4.0f));
      fixture.use(sun.texture);
      PhScene3dRenderer renderer;
      renderer.setSize(128, 128);
      renderer.setClearColor(kClearColor);
      renderer.postProcess().setFxaaEnabled(false);
      if (!renderer.render(fixture.scene))
        GTEST_SKIP() << "offscreen render unavailable";
      auto &picture = pictures.emplace_back();
      for (int y = 0; y < 128; ++y)
        for (int x = 0; x < 128; ++x)
          picture.push_back(std::pow(renderer.image()->getPixel(x, y).r, 2.2f));
    }
    const float brightest = std::ranges::max(pictures[1]);
    EXPECT_GT(brightest, 0.1f);
    EXPECT_LT(brightest, 0.95f);
    float worst = 0.0f;
    for (size_t i = 0; i < pictures[0].size(); ++i)
      worst = std::max(worst, std::abs(pictures[0][i] - pictures[1][i]));
    EXPECT_LT(worst / brightest, 0.1f) << "roughness " << roughness;
  }
}

// A mirror shows the picture as it is: only what is close to the sun is any
// brighter for it. (Some is: no surface is drawn smoother than 0.03.)
TEST_F(PhEnvironmentRender, AMirrorShowsASmallSunSmall) {
  EnvSceneFixture fixture;
  fixture.environment->setShowBackground(false);
  fixture.material->setBaseMetalness(1.0f);
  fixture.material->setSpecularRoughness(0.0f);
  Sun sun = sunAt(35.0f);
  fixture.environment->setRotation(150.0f);
  auto light = std::make_shared<PhLightComponent3d>();
  light->setColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  fixture.scene.rootNode()
      ->addChild(std::make_unique<PhNode3d>("Dark"))
      ->addComponent(std::move(light));
  fixture.use(sun.texture);
  PhScene3dRenderer renderer;
  renderer.setSize(128, 128);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  int lit = 0;
  for (int y = 0; y < 128; ++y)
    for (int x = 0; x < 128; ++x)
      lit += renderer.image()->getPixel(x, y).r > 0.1f;
  EXPECT_GT(lit, 0);
  EXPECT_LT(lit, 400); // of the ball's 3000
}

// In nits the sky and what it lights go by the camera's exposure, and else by
// nothing but themselves.
TEST_F(PhEnvironmentRender, SurroundingsInNitsAreExposed) {
  const auto draw = [](float intensity, bool inNits, bool exposes, PhColor &sky,
                       PhColor &ball) {
    EnvSceneFixture fixture;
    fixture.use(solidTexture(PhColor(0.5f, 0.5f, 0.5f, 1.0f)));
    fixture.environment->setIntensity(intensity);
    if (inNits)
      fixture.environment->setUnit(
          PhEnvironmentComponent3d::EnvironmentUnit::Nit);
    fixture.scene.runtimeCamera()->setManualExposure(exposes);
    return renderPixel(fixture.scene, 2, 2, sky) &&
           renderPixel(fixture.scene, 32, 32, ball);
  };
  PhCameraComponent3d camera;
  camera.setManualExposure(true);
  PhColor sky, ball, sameSky, sameBall;
  if (!draw(40000.0f, true, true, sky, ball))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_TRUE(
      draw(40000.0f * camera.exposureScale(), false, false, sameSky, sameBall));
  EXPECT_NEAR(sky.r, sameSky.r, 0.006f);
  EXPECT_NEAR(ball.r, sameBall.r, 0.006f);
  EXPECT_GT(ball.r, 0.1f);
  PhColor still, stillBall;
  ASSERT_TRUE(draw(1.0f, false, false, sky, ball));
  ASSERT_TRUE(draw(1.0f, false, true, still, stillBall));
  EXPECT_EQ(sky.r, still.r);
  EXPECT_EQ(ball.r, stillBall.r);
}
