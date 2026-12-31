#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPointCloudResource.hpp>
#include <resource/3d/PhSkin3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhPointCloudRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include <scene/3d/components/PhSkinComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <format>
#include <memory>
#include <mutex>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// A light that casts renders the scene's depth from its own point of view, and
// the shading pass looks each surface up in that map to decide whether the
// light reaches it. None of that is observable from the CPU, so these put a
// blocker between a light and a floor and check the floor went dark under it.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhShadowRender : public ::testing::Test {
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

bool PhShadowRender::_engineReady = false;

// A wide floor with a small blocker hovering over its middle, a light above,
// and a camera looking down. The centre of the frame is the floor directly
// under the blocker; the corners are floor the blocker cannot reach.
struct ShadowSceneFixture {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keepAlive;
  PhLightComponent3d *light = nullptr;
  PhNode3d *blockerNode = nullptr;

  explicit ShadowSceneFixture(PhLightComponent3d::LightType type =
                                  PhLightComponent3d::LightType::Spot) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    addSurface("Floor",
               std::make_shared<PhMesh3dResource>(
                   PhPrimitiveMesh3d::makePlaneGeometry(20.0f, 20.0f)),
               PhVector3f(0.0f, 0.0f, 0.0f));
    blockerNode =
        addSurface("Blocker",
                   std::make_shared<PhMesh3dResource>(
                       PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f)),
                   PhVector3f(0.0f, 2.0f, 0.0f));

    auto *lightNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    lightNode->transform().setPosition({0.0f, 8.0f, 0.0f});
    lightNode->transform().lookAt(PhVector3f::Zero());
    auto lightComponent = std::make_shared<PhLightComponent3d>();
    lightComponent->setLightType(type);
    // Bright enough that the floor eight units below still reads clearly: a
    // spot falls off as 1/d^2, so a value that lights a nearby surface leaves
    // this one at a tenth of the range and the measurement in the noise.
    lightComponent->setIntensity(80.0f);
    lightComponent->setRange(40.0f);
    lightComponent->setSpotAngle(45.0f);
    lightComponent->setCastShadows(true);
    light = lightComponent.get();
    lightNode->addComponent(std::move(lightComponent));

    // Off to one side and looking down, so the blocker does not sit between the
    // camera and the patch of floor being measured.
    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 7.0f, 7.0f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
  }

  PhNode3d *addSurface(const char *name, std::shared_ptr<PhMesh3dResource> mesh,
                       const PhVector3f &position) {
    keepAlive.push_back(mesh);
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    material->setSpecularRoughness(1.0f);
    material->setSpecularWeight(0.0f);
    keepAlive.push_back(material);

    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
    node->transform().setPosition(position);
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(meshComp));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
    return node;
  }
};

// Two patches of floor: the one the blocker shades, and one further forward
// that nothing covers.
//
// The points come from rendering the scene and looking (see
// DISABLED_DumpBrightness below), not from working out the projection: the
// blocker itself is drawn between them and the camera, and guessing put both
// samples on the wrong side of it.
bool sampleFloor(PhScene3d &scene, PhColor &shadowed, PhColor &lit) {
  PhScene3dRenderer renderer;
  renderer.setSize(128, 128);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  shadowed = image->getPixel(64, 64);
  lit = image->getPixel(64, 100);
  return true;
}

// Counts how many times the scene rasterized its depth maps. Nothing about the
// atlas is visible from the CPU, but every map is drawn by walking the same
// components, so a component that counts its own depth draws counts the passes.
class DepthPassCounter : public PhComponent3d {
public:
  int draws = 0;

  void renderDepth3d(const PhDepthRender3dContext &) override { ++draws; }
  // Constant: the maps are cached against this, and a counter that changed its
  // own signature would invalidate them by being watched.
  uint64_t depthSignature() const override { return 0x9E3779B97F4A7C15ull; }
};

DepthPassCounter *addDepthCounter(PhScene3d &scene) {
  auto *node =
      scene.rootNode()->addChild(std::make_unique<PhNode3d>("Counter"));
  auto counter = std::make_shared<DepthPassCounter>();
  auto *raw = counter.get();
  node->addComponent(std::move(counter));
  return raw;
}

bool renderOnce(PhScene3d &scene) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  renderer.postProcess().setFxaaEnabled(false);
  return renderer.render(scene);
}

// The floor along x from straight above, so near that the edge of a shadow is
// many pixels wide.
class FloorStrip {
public:
  // `across` metres of it round (`x`, 0, 0), as if there were no perspective.
  FloorStrip(ShadowSceneFixture &fixture, float x, float across,
             float height = 60.0f)
      : _scene(fixture.scene) {
    PhNode3d *node =
        _scene.rootNode()->addChild(std::make_unique<PhNode3d>("Above"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    node->addComponent(camera);
    node->transform().setPosition({x, height, 0.0f});
    node->transform().setRotation(PhQuaternionf::lookAt(
        PhVector3f(0.0f, -1.0f, 0.0f), PhVector3f(0.0f, 0.0f, 1.0f)));
    camera->setResolution({kPixels, kPixels});
    camera->setPerspective(2.0f * std::atan(0.5f * across / height) * 180.0f /
                               std::numbers::pi_v<float>,
                           height * 0.5f, height * 1.1f);
    _camera = camera.get();
  }

  static constexpr int kPixels = 256;

  // Red at each of kPixels places; empty without a GPU.
  std::vector<float> take() {
    _scene.setRuntimeCamera(_camera);
    PhScene3dRenderer renderer;
    renderer.setSize(kPixels, kPixels);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(_scene) || !renderer.image())
      return {};
    const PhMatrix4f view = _camera->getViewProjectionMatrix(1.0f);
    std::vector<float> row(kPixels);
    for (int i = 0; i < kPixels; ++i)
      row[static_cast<size_t>(view(0, 0) > 0.0f ? i : kPixels - 1 - i)] =
          linear(renderer.image()->getPixel(i, kPixels / 2).r);
    return row;
  }

  // Of a picture for display.
  static float linear(float value) { return std::pow(value, 2.2f); }

private:
  PhScene3d &_scene;
  PhCameraComponent3d *_camera = nullptr;
};

// What share of the lamp each place gets, by what it gets without shadows.
std::vector<float> shares(ShadowSceneFixture &fixture, FloorStrip &strip) {
  std::vector<float> row = strip.take();
  fixture.light->setCastShadows(false);
  const std::vector<float> all = strip.take();
  fixture.light->setCastShadows(true);
  for (size_t i = 0; i < row.size() && i < all.size(); ++i)
    row[i] /= std::max(all[i], 1e-4f);
  return row;
}

// How many of them get some of it and not all, by a tenth.
float between(const std::vector<float> &shares) {
  return static_cast<float>(std::ranges::count_if(
      shares, [](float each) { return each > 0.1f && each < 0.9f; }));
}

// A lamp to the left, 6 m above the blocker, or a sun that comes from there at
// half a right angle. Where the shadow of the blocker's right edge falls.
float lightFromTheLeft(ShadowSceneFixture &fixture) {
  PhTransformf &at = fixture.light->node()->transform();
  if (fixture.light->lightType() ==
      PhLightComponent3d::LightType::Directional) {
    fixture.light->setIntensity(1.0f);
    at.setPosition({-5.0f, 5.0f, 0.0f});
    at.lookAt(PhVector3f::Zero());
    return 3.0f;
  }
  fixture.light->setIntensity(30.0f);
  at.setPosition({-2.0f, 8.0f, 0.0f});
  at.lookAt(PhVector3f(-2.0f, 0.0f, 0.0f));
  return 2.0f;
}

} // namespace

// A spot light with a blocker in front of it darkens the floor behind it.
TEST_F(PhShadowRender, SpotLightCastsAShadow) {
  ShadowSceneFixture fixture;

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  ASSERT_GT(lit.r, 0.2f) << "the unshadowed floor is not lit at all";
  EXPECT_LT(shadowed.r, lit.r * 0.5f)
      << "the floor under the blocker is as bright as the floor beside it";
}

// One that takes none is lit as if nothing were in the way, and goes on
// throwing its own; the others still take them.
TEST_F(PhShadowRender, AFloorCanGoWithoutShadows) {
  ShadowSceneFixture fixture;
  auto *floor = fixture.scene.rootNode()->getChild(0);
  auto *renderer = floor->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  PhColor under, beside;
  if (!sampleFloor(fixture.scene, under, beside))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_LT(under.r, beside.r * 0.5f);

  renderer->setReceiveShadows(false);
  PhColor lit, besideLit;
  ASSERT_TRUE(sampleFloor(fixture.scene, lit, besideLit));
  EXPECT_GT(lit.r, beside.r * 0.9f);
  EXPECT_NEAR(besideLit.r, beside.r, 0.01f);

  renderer->setReceiveShadows(true);
  fixture.blockerNode->getComponent<PhMeshRendererComponent3d>()
      ->setReceiveShadows(false);
  PhColor again;
  ASSERT_TRUE(sampleFloor(fixture.scene, again, besideLit));
  EXPECT_NEAR(again.r, under.r, 0.01f);
}

// A cone that is nearly flat still has a map fine enough for something thin.
TEST_F(PhShadowRender, AWideSpotLightSeesWhatIsThin) {
  ShadowSceneFixture fixture;
  fixture.light->setSpotAngle(80.0f);
  fixture.blockerNode->transform().setScale({0.15f, 1.0f, 1.0f});

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(lit.r, 0.2f) << "the unshadowed floor is not lit at all";
  EXPECT_LT(shadowed.r, lit.r * 0.2f);
}

// The same for a directional light, which has no position and fits its
// projection around the scene instead.
TEST_F(PhShadowRender, DirectionalLightCastsAShadow) {
  ShadowSceneFixture fixture(PhLightComponent3d::LightType::Directional);

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  ASSERT_GT(lit.r, 0.2f) << "the unshadowed floor is not lit at all";
  EXPECT_LT(shadowed.r, lit.r * 0.5f);
}

// A cutout whose texture is clear all over (a hair card's gaps, say) casts
// no shadow through its holes; drawn solid, it would.
TEST_F(PhShadowRender, ACutoutsHolesLetTheLightThrough) {
  ShadowSceneFixture fixture;
  auto image = std::make_shared<PhImage>(2, 2, PhImage::Format::RGBA8);
  std::memset(image->data(), 0, 2 * 2 * 4);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  material->setAlphaCutoff(0.5f);
  fixture.blockerNode->getComponent<PhMeshRendererComponent3d>()->setMaterialAt(
      0, material);

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(lit.r, 0.2f) << "the unshadowed floor is not lit at all";
  EXPECT_GT(shadowed.r, lit.r * 0.8f) << "the holes cast a shadow";

  // The same texture, opaque now: the cutout casts again, and the cached
  // maps see the change.
  image = std::make_shared<PhImage>(2, 2, PhImage::Format::RGBA8);
  std::memset(image->data(), 255, 2 * 2 * 4);
  auto opaque = std::make_shared<PhImageTextureResource>();
  opaque->setImage(image);
  opaque->prepareGpuResources();
  material->setBaseColorMap(PhRef<PhTextureResource>(opaque));
  ASSERT_TRUE(sampleFloor(fixture.scene, shadowed, lit));
  EXPECT_LT(shadowed.r, lit.r * 0.5f);
}

// The holes are where the picture is, however it lies on the surface.
TEST_F(PhShadowRender, ACutoutsHolesAreWhereItsMapLies) {
  ShadowSceneFixture fixture;
  auto image = std::make_shared<PhImage>(2, 1, PhImage::Format::RGBA8);
  image->setPixel(0, 0, PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  image->setPixel(1, 0, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColorMap(PhRef<PhTextureResource>(texture));
  material->setAlphaCutoff(0.5f);
  // All of the surface is within one of its two halves.
  material->setUvScale({0.01f, 0.01f});
  material->setUvOffset({0.25f, 0.0f});
  fixture.blockerNode->getComponent<PhMeshRendererComponent3d>()->setMaterialAt(
      0, material);
  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(shadowed.r, lit.r * 0.8f);
  material->setUvOffset({0.75f, 0.0f});
  ASSERT_TRUE(sampleFloor(fixture.scene, shadowed, lit));
  EXPECT_LT(shadowed.r, lit.r * 0.5f);
  // Turned half way round, back to the first.
  material->setMapPlacements(
      {{PhPbrMap::BaseColor, {{0.01f, 0.01f}, {0.27f, 0.0f}, 180.0f}}});
  ASSERT_TRUE(sampleFloor(fixture.scene, shadowed, lit));
  EXPECT_GT(shadowed.r, lit.r * 0.8f);

  // By the second coordinates there is no picture, and no hole, until the mesh
  // has them.
  PhUvPlacement second;
  second.uvSet = 1;
  material->setMapPlacements({{PhPbrMap::BaseColor, second}});
  ASSERT_TRUE(sampleFloor(fixture.scene, shadowed, lit));
  EXPECT_LT(shadowed.r, lit.r * 0.5f);
  auto *mesh =
      fixture.blockerNode->getComponent<PhMeshComponent3d>()->mesh().get();
  const auto all = [&](float u) {
    auto next = std::make_shared<PhMesh3d>(*mesh->mesh());
    next->setSecondTexCoords(
        std::vector<PhVector2f>(next->vertexCount(), {u, 0.5f}));
    mesh->setMesh(std::move(next));
    ASSERT_TRUE(sampleFloor(fixture.scene, shadowed, lit));
  };
  all(0.25f);
  EXPECT_GT(shadowed.r, lit.r * 0.8f);
  all(0.75f);
  EXPECT_LT(shadowed.r, lit.r * 0.5f);
}

// Those of one mesh are drawn into the maps together, more than one draw has
// room for: the picture is as if each had a mesh of its own.
TEST_F(PhShadowRender, ManyOfOneMeshCastTheirOwnShadows) {
  constexpr int kAcross = 7;
  enum class Kind { Plain, Cut, Faint };
  const auto pictures = [&](bool isShared, Kind kind, bool casts) {
    ShadowSceneFixture fixture(PhLightComponent3d::LightType::Directional);
    fixture.light->setIntensity(3.0f);
    fixture.blockerNode->getComponent<PhMeshRendererComponent3d>()
        ->setCastShadows(false);
    auto image = std::make_shared<PhImage>(2, 1, PhImage::Format::RGBA8);
    image->setPixel(0, 0, PhColor(1.0f, 1.0f, 1.0f, 0.0f));
    image->setPixel(1, 0, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    auto cut = std::make_shared<PhPbrMaterial3dResource>();
    cut->setBaseColorMap(PhRef<PhTextureResource>(texture));
    cut->setAlphaCutoff(0.5f);
    auto faint = std::make_shared<PhPbrMaterial3dResource>();
    faint->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
    faint->setTransparent(true);
    faint->setTranslucentShadow(true);
    std::shared_ptr<PhMesh3dResource> mesh;
    for (int i = 0; i < kAcross * kAcross; ++i) {
      if (!mesh || !isShared)
        mesh = std::make_shared<PhMesh3dResource>(
            PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f));
      const auto x = static_cast<float>(i % kAcross - kAcross / 2);
      const auto z = static_cast<float>(i / kAcross - kAcross / 2);
      PhNode3d *node = fixture.addSurface("One", mesh, {x, 1.0f, z});
      // Each of a size of its own, and some of them mirrored.
      const float size = 0.3f + 0.01f * static_cast<float>(i);
      node->transform().setScale({i % 3 == 0 ? -size : size, 1.0f, size});
      auto *renderer = node->getComponent<PhMeshRendererComponent3d>();
      renderer->setCastShadows(casts);
      if (kind != Kind::Plain)
        renderer->setMaterialAt(0, kind == Kind::Cut ? cut : faint);
    }
    PhScene3dRenderer renderer;
    renderer.setSize(256, 256);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    std::vector<float> all;
    if (renderer.render(fixture.scene))
      if (const PhImage *image = renderer.image())
        for (int at = 0; at < 256 * 256; ++at)
          all.push_back(image->getPixel(at % 256, at / 256).r);
    return all;
  };
  const auto differing = [](const std::vector<float> &a,
                            const std::vector<float> &b) {
    size_t count = 0;
    for (size_t i = 0; i < a.size(); ++i)
      count += std::abs(a[i] - b[i]) > 0.02f;
    return count;
  };
  for (const Kind kind : {Kind::Plain, Kind::Cut, Kind::Faint}) {
    SCOPED_TRACE(static_cast<int>(kind));
    const auto together = pictures(true, kind, true);
    if (together.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    const auto alone = pictures(false, kind, true);
    ASSERT_EQ(together.size(), alone.size());
    // Where one ends may be rounded otherwise.
    EXPECT_LT(differing(together, alone), 20u);
    EXPECT_GT(differing(together, pictures(true, kind, false)), 1000u);
  }
}

// castShadows is what asks for any of this. With it off the light reaches
// everything, which is how the engine behaved before shadows existed.
TEST_F(PhShadowRender, CastShadowsOffLeavesTheFloorLit) {
  ShadowSceneFixture fixture;
  fixture.light->setCastShadows(false);

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_NEAR(shadowed.r, lit.r, 0.08f)
      << "something darkened the floor with shadows switched off";
}

// The map follows the geometry: moving the blocker aside lets the light back
// through, so the map is re-rendered rather than cached against the first
// frame.
TEST_F(PhShadowRender, ShadowFollowsMovedGeometry) {
  ShadowSceneFixture fixture;

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_LT(shadowed.r, lit.r * 0.5f) << "there was no shadow to begin with";

  fixture.blockerNode->transform().setPosition({40.0f, 2.0f, 0.0f});

  PhColor afterMove;
  PhColor litAfterMove;
  ASSERT_TRUE(sampleFloor(fixture.scene, afterMove, litAfterMove));
  EXPECT_GT(afterMove.r, shadowed.r + 0.05f)
      << "the shadow stayed where the blocker used to be";
}

// A surface the light does not reach at all is dark whether or not anything
// blocks it -- the shadow term must not brighten anything.
TEST_F(PhShadowRender, ShadowsNeverAddLight) {
  ShadowSceneFixture fixture;
  // Point the light away from the scene entirely.
  auto *lightNode = fixture.light->node();
  ASSERT_NE(lightNode, nullptr);
  lightNode->transform().lookAt(PhVector3f(0.0f, 40.0f, 0.0f));

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_LT(shadowed.r, 0.1f);
  EXPECT_LT(lit.r, 0.1f);
}

// ── One atlas, shared ────────────────────────────────────────────────────────

// A light's shadow map and a projector's occlusion map are the same thing --
// the scene's depth from a viewpoint -- so they are tiles of one texture. Both
// have to survive being in it together: tiles must not overlap, and clearing
// for the first must not wipe the ones already drawn.
TEST_F(PhShadowRender, AProjectorAndAShadowShareTheAtlas) {
  ShadowSceneFixture fixture;

  // Aimed at a different part of the floor from a different direction: its map
  // must be a genuinely different view for a tile collision to show, and its
  // image is opaque, so it must not land on the floor being measured.
  auto *node = fixture.scene.rootNode()->addChild(
      std::make_unique<PhNode3d>("Projector"));
  node->transform().setPosition({1.0f, 4.0f, -7.0f});
  node->transform().lookAt(PhVector3f(0.0f, 0.0f, -7.0f));
  auto projector = std::make_shared<PhProjectorComponent3d>();
  projector->setPerspective(60.0f, 0.1f, 100.0f);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(
      PhImage::createSolid(8, 8, PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  texture->prepareGpuResources();
  projector->setTexture(PhRef<PhTextureResource>(texture));
  node->addComponent(projector);

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  // The shadow still reads, so the projector's map did not land on top of the
  // light's -- and did not erase it by clearing.
  ASSERT_GT(lit.r, 0.2f) << "the unshadowed floor is not lit at all";
  EXPECT_LT(shadowed.r, lit.r * 0.5f)
      << "the shadow is gone now that a projector shares the atlas";
}

// ── Reuse ────────────────────────────────────────────────────────────────────

// Points are in the way of light where they are asked to be: of any shape, for
// a sun too, which has to reach up to them, and as they are now.
TEST_F(PhShadowRender, PointsCastAShadowWhereAskedTo) {
  using Light = PhLightComponent3d::LightType;
  for (const Light type : {Light::Spot, Light::Directional})
    for (const PhPointShape shape :
         {PhPointShape::Square, PhPointShape::Round, PhPointShape::Cube}) {
      SCOPED_TRACE(std::format("light {} shape {}", int(type), int(shape)));
      ShadowSceneFixture fixture(type);
      if (type == Light::Directional)
        fixture.light->setIntensity(0.5f);
      fixture.blockerNode->setActive(false);
      const auto sheet = [](float x) {
        std::vector<PhPointCloud::Point> points;
        for (int i = -20; i <= 20; ++i)
          for (int j = -20; j <= 20; ++j)
            points.push_back(
                {PhVector3f(x + float(i) * 0.05f, 2.0f, float(j) * 0.05f),
                 PhColor::White, 0});
        PhPointCloud cloud;
        cloud.setPoints(points);
        return cloud;
      };
      auto cloud = std::make_shared<PhPointCloudResource>();
      cloud->setPointCloud(sheet(0.0f));
      auto points = std::make_shared<PhPointCloudRendererComponent3d>();
      points->setPointCloud(cloud);
      points->setPointShape(shape);
      points->setSizeUnit(PhPointSizeUnit::Metres);
      points->setPointSize(0.08f);
      fixture.scene.rootNode()->createChild("Cloud")->addComponent(points);

      PhColor under, beside;
      if (!sampleFloor(fixture.scene, under, beside))
        GTEST_SKIP() << "offscreen render unavailable";
      ASSERT_GT(beside.r, 0.2f);
      EXPECT_GT(under.r, beside.r * 0.8f) << "it was not asked to";
      EXPECT_EQ(points->depthSignature(), 0u);
      points->setCastShadows(true);
      ASSERT_TRUE(sampleFloor(fixture.scene, under, beside));
      EXPECT_LT(under.r, beside.r * 0.5f);
      // Mostly seen through.
      points->setColorMode(PhPointCloudColorMode::Constant);
      points->setConstantColor(PhColor(1.0f, 1.0f, 1.0f, 0.3f));
      ASSERT_TRUE(sampleFloor(fixture.scene, under, beside));
      EXPECT_GT(under.r, beside.r * 0.8f);
      points->setConstantColor(PhColor::White);
      // Others in their place, by the very next picture.
      cloud->setPointCloud(sheet(8.0f));
      ASSERT_TRUE(sampleFloor(fixture.scene, under, beside));
      EXPECT_GT(under.r, beside.r * 0.8f) << "the shadow of those before";
      cloud->setPointCloud(sheet(0.0f));
      ASSERT_TRUE(sampleFloor(fixture.scene, under, beside));
      EXPECT_LT(under.r, beside.r * 0.5f);
    }
}

// The maps depend on the geometry and on where the light stands, not on the
// camera looking at the result. Rendering the same still scene again must not
// rebuild them.
TEST_F(PhShadowRender, DepthMapsAreReusedWhenNothingMoves) {
  ShadowSceneFixture fixture;
  auto *counter = addDepthCounter(fixture.scene);

  // One render is enough: a mesh's version tracks its data, not whether it has
  // been uploaded yet, so making it resident does not invalidate the maps that
  // were just built from it.
  if (!renderOnce(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";

  const int settled = counter->draws;
  ASSERT_GT(settled, 0) << "no depth map was rendered at all";

  ASSERT_TRUE(renderOnce(fixture.scene));
  EXPECT_EQ(counter->draws, settled)
      << "the depth maps were rebuilt for a scene in which nothing changed";
}

// And the other direction: the cache must not outlive what it was built from.
TEST_F(PhShadowRender, MovingGeometryRebuildsTheMaps) {
  ShadowSceneFixture fixture;
  auto *counter = addDepthCounter(fixture.scene);

  if (!renderOnce(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  const int settled = counter->draws;
  ASSERT_GT(settled, 0);

  fixture.blockerNode->transform().setPosition({1.0f, 2.0f, 0.0f});
  ASSERT_TRUE(renderOnce(fixture.scene));
  EXPECT_GT(counter->draws, settled)
      << "the blocker moved and its shadow map was kept anyway";
}

// With much standing still, only what moves is drawn anew, over a map kept of
// the rest. The picture is the same to the bit as of a scene never drawn
// before.
TEST_F(PhShadowRender, WhatMovesOverAKeptMapLooksAsDrawnAnew) {
  class Heavy : public DepthPassCounter {
  public:
    size_t depthTriangles() const override { return 1'000'000; }
  };
  const auto pixels = [](PhScene3d &scene) {
    PhScene3dRenderer renderer;
    renderer.setSize(128, 128);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    const PhImage *image = renderer.render(scene) ? renderer.image() : nullptr;
    return image
               ? std::vector<uint8_t>(
                     image->data(),
                     image->data() + size_t(128) * 128 * image->bytesPerPixel())
               : std::vector<uint8_t>();
  };
  for (const auto type : {PhLightComponent3d::LightType::Directional,
                          PhLightComponent3d::LightType::Spot,
                          PhLightComponent3d::LightType::Point}) {
    SCOPED_TRACE(static_cast<int>(type));
    ShadowSceneFixture fixture(type);
    auto heavy = std::make_shared<Heavy>();
    fixture.scene.rootNode()->createChild("Heavy")->addComponent(heavy);
    auto first = pixels(fixture.scene);
    if (first.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    int settled = 0;
    std::vector<uint8_t> before = first;
    for (int step = 1; step <= 4; ++step) {
      const PhVector3f at(0.4f * static_cast<float>(step), 2.0f, 0.3f);
      fixture.blockerNode->transform().setPosition(at);
      const auto now = pixels(fixture.scene);
      ShadowSceneFixture anew(type);
      anew.blockerNode->transform().setPosition(at);
      EXPECT_EQ(now, pixels(anew.scene)) << "step " << step;
      EXPECT_NE(now, before);
      before = now;
      if (step == 1)
        settled = heavy->draws;
    }
    EXPECT_EQ(heavy->draws, settled) << "what stood still was drawn again";
    fixture.blockerNode->transform().setPosition({0.0f, 2.0f, 0.0f});
    EXPECT_EQ(pixels(fixture.scene), first);
  }
}

// What a light does not reach is not in its map, and leaves it as it is.
TEST_F(PhShadowRender, WhatALightDoesNotReachLeavesItsMap) {
  ShadowSceneFixture fixture; // a spot, straight down
  auto *counter = addDepthCounter(fixture.scene);
  PhNode3d *aside =
      fixture.addSurface("Aside",
                         std::make_shared<PhMesh3dResource>(
                             PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f)),
                         PhVector3f(200.0f, 0.0f, 0.0f));
  if (!renderOnce(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  const int settled = counter->draws;
  aside->transform().setPosition({201.0f, 0.0f, 0.0f});
  ASSERT_TRUE(renderOnce(fixture.scene));
  EXPECT_EQ(counter->draws, settled);
  // Until it comes under the light.
  aside->transform().setPosition({0.0f, 3.0f, 0.0f});
  ASSERT_TRUE(renderOnce(fixture.scene));
  EXPECT_GT(counter->draws, settled);
}

// A view goes without what is beside it or behind it, and has it once it turns
// there.
TEST_F(PhShadowRender, AViewGoesWithoutWhatIsNotInIt) {
  class Boxed : public PhComponent3d {
  public:
    int draws = 0;
    void render3d(const PhRender3dContext &) override { ++draws; }
    PhAABB drawnBounds() const override {
      PhAABB box;
      box.expand(PhVector3f(-0.5f, -0.5f, -0.5f));
      box.expand(PhVector3f(0.5f, 0.5f, 0.5f));
      return box.transformed(node()->worldMatrix());
    }
  };
  ShadowSceneFixture fixture;
  auto boxed = std::make_shared<Boxed>();
  auto *node = fixture.scene.rootNode()->createChild("Boxed");
  node->addComponent(boxed);
  const auto drawnAt = [&](const PhVector3f &at) {
    node->transform().setPosition(at);
    boxed->draws = 0;
    EXPECT_TRUE(renderOnce(fixture.scene));
    return boxed->draws;
  };
  if (!renderOnce(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(drawnAt({0.0f, 0.0f, 0.0f}), 0);
  EXPECT_EQ(drawnAt({40.0f, 0.0f, 0.0f}), 0);
  EXPECT_EQ(drawnAt({0.0f, 14.0f, 14.0f}), 0) << "behind the camera";
  // Further than the camera sees: the pipelines do not cut it off.
  EXPECT_GT(drawnAt({0.0f, -140.0f, -140.0f}), 0);
}
// One that its bones move does not move its node, and on the GPU the mesh is
// the same one all along.
TEST_F(PhShadowRender, BonesThatMoveRebuildTheMaps) {
  for (const bool onGpu : {true, false}) {
    SCOPED_TRACE(onGpu);
    ShadowSceneFixture fixture;
    auto *mesh = fixture.blockerNode->getComponent<PhMeshComponent3d>();
    auto skinned = std::make_shared<PhMesh3d>(*mesh->mesh()->mesh());
    skinned->setInfluences(
        std::vector<PhMesh3d::Influence>(skinned->vertexCount()));
    mesh->mesh()->setMesh(skinned);
    auto *skeleton = fixture.scene.rootNode()->createChild("Skeleton");
    skeleton->transform().setPosition({0.0f, 2.0f, 0.0f});
    auto *bone = skeleton->createChild("Bone");
    auto joints = std::make_shared<PhSkin3dResource>();
    joints->setJoints({{"Bone", PhMatrix4f::Identity()}});
    auto skin = std::make_shared<PhSkinComponent3d>();
    skin->setSkin(PhRef<PhSkin3dResource>(joints));
    skin->setSkeleton(PhRef<PhNode3d>(skeleton));
    skin->setGpu(onGpu);
    fixture.blockerNode->addComponent(skin);
    const auto sample = [&](PhColor &under, PhColor &beside) {
      {
        std::lock_guard lock(PhGpuServer::renderMutex());
        fixture.scene.updateContent();
      }
      return sampleFloor(fixture.scene, under, beside);
    };
    PhColor under, beside;
    if (!sample(under, beside))
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_LT(under.r, beside.r * 0.5f);
    bone->transform().setPosition({30.0f, 0.0f, 0.0f});
    ASSERT_TRUE(sample(under, beside));
    EXPECT_GT(under.r, beside.r * 0.8f) << "the shadow of the pose before";
  }
}

// Moving a caster is not the only way its map goes stale. Swapping the geometry
// itself has to invalidate too -- which is the whole reason a mesh carries a
// version, now that the version tracks the data rather than the upload.
TEST_F(PhShadowRender, ReplacedGeometryRebuildsTheMaps) {
  ShadowSceneFixture fixture;
  auto *counter = addDepthCounter(fixture.scene);

  if (!renderOnce(fixture.scene))
    GTEST_SKIP() << "offscreen render unavailable";
  const int settled = counter->draws;
  ASSERT_GT(settled, 0);

  auto *meshComp = fixture.blockerNode->getComponent<PhMeshComponent3d>();
  ASSERT_NE(meshComp, nullptr);
  auto replacement = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(6.0f, 6.0f));
  fixture.keepAlive.push_back(replacement);
  meshComp->mesh().get()->setMesh(replacement->mesh());

  ASSERT_TRUE(renderOnce(fixture.scene));
  EXPECT_GT(counter->draws, settled)
      << "the blocker's geometry was replaced and its shadow map was kept";
}

// ── Point lights ─────────────────────────────────────────────────────────────

// A point light shines everywhere, so its map is six -- one down each axis, in
// six consecutive tiles. Both the pass that draws them and the shading that
// reads them work out the frames from the same six vectors, and the two
// agreeing is the whole of it: get a sign wrong and the shadow lands on the
// wrong face, or on no face.
//
// The blocker sits between the light and the floor along -Y, so this is the
// -Y face. The one below covers the rest.
TEST_F(PhShadowRender, PointLightCastsAShadow) {
  ShadowSceneFixture fixture(PhLightComponent3d::LightType::Point);

  PhColor shadowed;
  PhColor lit;
  if (!sampleFloor(fixture.scene, shadowed, lit))
    GTEST_SKIP() << "offscreen render unavailable";

  ASSERT_GT(lit.r, 0.2f) << "the unshadowed floor is not lit at all";
  EXPECT_LT(shadowed.r, lit.r * 0.5f)
      << "the floor under the blocker is as bright as the floor beside it";
}

// The edge of a shadow is a few steps of light, whichever way the light has its
// map: a hard one is a staircase.
TEST_F(PhShadowRender, EdgesOfShadowsAreFiltered) {
  using Type = PhLightComponent3d::LightType;
  for (const Type type : {Type::Point, Type::Spot, Type::Directional}) {
    ShadowSceneFixture fixture(type);
    FloorStrip strip(fixture, lightFromTheLeft(fixture), 0.3f);
    const std::vector<float> row = shares(fixture, strip);
    if (row.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    std::vector<float> steps = row;
    std::ranges::sort(steps);
    steps.erase(std::unique(steps.begin(), steps.end(),
                            [](float a, float b) { return b - a < 0.02f; }),
                steps.end());
    EXPECT_GE(steps.size(), 4u) << static_cast<int>(type);
    EXPECT_LT(std::ranges::min(row), 0.05f) << static_cast<int>(type);
    EXPECT_GT(std::ranges::max(row), 0.95f) << static_cast<int>(type);
  }
}

// What stands on the floor throws its shadow from where it stands, and the
// floor none on itself, however the light falls.
TEST_F(PhShadowRender, ShadowsBeginWhereThingsStand) {
  ShadowSceneFixture fixture(PhLightComponent3d::LightType::Directional);
  fixture.light->setIntensity(3.0f);
  // Out of the light's way, and of the picture.
  fixture.blockerNode->transform().setPosition({0.0f, -5.0f, 0.0f});
  PhNode3d *step = fixture.addSurface(
      "Step",
      std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 0.2f, 1.0f)),
      PhVector3f(-0.5f, 0.1f, 0.0f));
  ASSERT_NE(step, nullptr);
  // From the left at half a right angle: its shadow is as long as it is high.
  fixture.light->node()->transform().setPosition({-5.0f, 5.0f, 0.0f});
  fixture.light->node()->transform().lookAt(PhVector3f::Zero());
  FloorStrip strip(fixture, 0.3f, 0.6f);
  const std::vector<float> row = strip.take();
  if (row.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  const float lit = std::ranges::max(row);
  ASSERT_GT(lit, 0.05f);
  // 0 to 0.6 m, a little of perspective aside.
  const auto dark =
      std::ranges::count_if(row, [&](float each) { return each < lit * 0.5f; });
  EXPECT_NEAR(static_cast<float>(dark) * 0.6f / FloorStrip::kPixels, 0.2f,
              0.03f);
}

TEST_F(PhShadowRender, SurfacesThrowNoShadowOnThemselves) {
  using Type = PhLightComponent3d::LightType;
  struct Case {
    Type type;
    float away; // degrees between the light and straight down
    float size; // sourceRadius or angularDiameter
  };
  std::vector<Case> cases;
  for (const float away : {0.0f, 30.0f, 60.0f, 80.0f})
    for (const bool wide : {false, true}) {
      cases.push_back({Type::Directional, away, wide ? 3.0f : 0.0f});
      cases.push_back({Type::Point, away, wide ? 0.3f : 0.0f});
      cases.push_back({Type::Spot, away, wide ? 0.3f : 0.0f});
    }
  for (const Case &each : cases) {
    ShadowSceneFixture fixture(each.type);
    // Out of the light's way, and of the picture.
    fixture.blockerNode->transform().setPosition({0.0f, -5.0f, 0.0f});
    const float angle = each.away * std::numbers::pi_v<float> / 180.0f;
    fixture.light->node()->transform().setPosition(
        {-8.0f * std::sin(angle), 8.0f * std::cos(angle), 0.0f});
    fixture.light->node()->transform().lookAt(PhVector3f::Zero());
    if (each.type == Type::Directional)
      fixture.light->setIntensity(2.0f);
    fixture.light->setSourceRadius(each.size);
    fixture.light->setAngularDiameter(each.size);
    FloorStrip strip(fixture, 0.0f, 6.0f);
    const std::vector<float> with = strip.take();
    if (with.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    fixture.light->setCastShadows(false);
    const std::vector<float> without = strip.take();
    ASSERT_GT(std::ranges::max(without), 0.01f);
    float worst = 0.0f;
    for (size_t i = 0; i < with.size(); ++i)
      worst = std::max(worst, 1.0f - with[i] / std::max(without[i], 1e-4f));
    EXPECT_LT(worst, 0.05f) << "type " << static_cast<int>(each.type) << " at "
                            << each.away << " degrees, size " << each.size;
  }
}

// By as much as is right for how large what shines is, and how far above the
// floor what is in its way.
TEST_F(PhShadowRender, ALargerLampHasSofterShadows) {
  using Type = PhLightComponent3d::LightType;
  for (const Type type : {Type::Point, Type::Spot, Type::Directional}) {
    ShadowSceneFixture fixture(type);
    const bool isSun = type == Type::Directional;
    FloorStrip strip(fixture, lightFromTheLeft(fixture), 2.0f);
    const std::vector<float> hard = shares(fixture, strip);
    if (hard.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    fixture.light->setSourceRadius(0.6f);
    fixture.light->setAngularDiameter(11.42f); // 0.2 m at 1 m
    const std::vector<float> soft = shares(fixture, strip);
    const float metres = 2.0f / FloorStrip::kPixels;
    EXPECT_LT(between(hard) * metres, 0.08f) << static_cast<int>(type);
    // Square to the light 1.2 m by 2 / 6, or 0.2 by the 2.83 m the light goes
    // from the edge on; on the floor more by how low it comes. Of that a disk
    // is uncovered from a tenth to nine in 0.69.
    const float wide =
        isSun ? 0.2f * 2.83f / 0.707f : 1.2f * (2.0f / 6.0f) / 0.894f;
    EXPECT_NEAR(between(soft) * metres, 0.69f * wide, 0.2f * wide)
        << static_cast<int>(type);
    EXPECT_GT(std::ranges::max(soft), 0.97f) << static_cast<int>(type);
  }
}

// In a scene that is large, one map of all of it has no room for what is small;
// several, of what is seen, have.
TEST_F(PhShadowRender, CascadesShowWhatIsSmallInALargeScene) {
  ShadowSceneFixture fixture(PhLightComponent3d::LightType::Directional);
  fixture.light->setIntensity(2.0f);
  fixture.addSurface("Ground",
                     std::make_shared<PhMesh3dResource>(
                         PhPrimitiveMesh3d::makePlaneGeometry(600.0f, 600.0f)),
                     PhVector3f(0.0f, -0.01f, 0.0f));
  // A slat of 0.2 m across, 1 m up, lit from the side.
  fixture.blockerNode->transform().setPosition({0.0f, 1.0f, 0.0f});
  fixture.blockerNode->transform().setScale({0.1f, 1.0f, 1.0f});
  fixture.light->node()->transform().setPosition({-5.0f, 5.0f, 0.0f});
  fixture.light->node()->transform().lookAt(PhVector3f::Zero());
  FloorStrip strip(fixture, 1.0f, 1.2f, 20.0f);
  const auto darkness = [&](const std::vector<float> &row) {
    const float lit = std::ranges::max(row);
    float sum = 0.0f;
    for (const float each : row)
      sum += 1.0f - each / lit;
    return sum * 1.2f / FloorStrip::kPixels;
  };
  fixture.light->setShadowCascades(4);
  fixture.light->setShadowDistance(40.0f);
  const std::vector<float> fine = strip.take();
  if (fine.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(std::ranges::min(fine), std::ranges::max(fine) * 0.1f);
  EXPECT_NEAR(darkness(fine), 0.2f, 0.03f);
  // Nothing further off than that has a shadow.
  fixture.light->setShadowDistance(15.0f);
  EXPECT_LT(darkness(strip.take()), 0.01f);

  // Another view has its own, and then the first again as it was.
  fixture.light->setShadowDistance(40.0f);
  FloorStrip wide(fixture, 5.0f, 10.0f, 30.0f);
  EXPECT_FALSE(wide.take().empty());
  EXPECT_EQ(strip.take(), fine);
}

// A part of the shadow, for looks.
TEST_F(PhShadowRender, ShadowsCanBeAsDarkAsAskedFor) {
  ShadowSceneFixture fixture;
  auto *floor = fixture.scene.rootNode()
                    ->getChild(0)
                    ->getComponent<PhMeshRendererComponent3d>();
  PhColor under, beside;
  floor->setShadowStrength(0.0f);
  if (!sampleFloor(fixture.scene, under, beside))
    GTEST_SKIP() << "offscreen render unavailable";
  const float lit = FloorStrip::linear(under.r);
  floor->setShadowStrength(0.5f);
  PhColor besideHalf;
  ASSERT_TRUE(sampleFloor(fixture.scene, under, besideHalf));
  EXPECT_NEAR(FloorStrip::linear(under.r), lit * 0.5f, lit * 0.03f);
  EXPECT_NEAR(besideHalf.r, beside.r, 0.01f);
}

// What the picture shows close by is in the way of the light too, without a
// map.
TEST_F(PhShadowRender, ContactShadowsAreFoundInThePicture) {
  ShadowSceneFixture fixture(PhLightComponent3d::LightType::Directional);
  fixture.addSurface("Step",
                     std::make_shared<PhMesh3dResource>(
                         PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 0.2f, 1.0f)),
                     PhVector3f(-0.5f, 0.1f, 0.0f));
  // Out of the way.
  fixture.blockerNode->transform().setPosition({0.0f, -5.0f, 0.0f});
  lightFromTheLeft(fixture);
  fixture.light->setCastShadows(false);
  FloorStrip strip(fixture, 0.0f, 1.0f, 10.0f);
  const std::vector<float> without = strip.take();
  if (without.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  fixture.light->setContactShadowDistance(0.6f);
  const std::vector<float> with = strip.take();
  // The step is as long to the right as it is high, from the middle on.
  int wrong = 0;
  for (int i = 0; i < FloorStrip::kPixels; ++i) {
    const float x = (static_cast<float>(i) + 0.5f) / FloorStrip::kPixels - 0.5f;
    if (std::abs(x) < 0.03f || std::abs(x - 0.2f) < 0.05f)
      continue;
    const float share =
        with[static_cast<size_t>(i)] / without[static_cast<size_t>(i)];
    const bool isDark = x > 0.0f && x < 0.2f;
    wrong += isDark ? share > 0.1f : share < 0.95f;
  }
  EXPECT_LE(wrong, 2);
}

// What is seen through keeps all of the light from what is behind it, unless
// its shadow is to be as dark as it is opaque.
TEST_F(PhShadowRender, WhatIsSeenThroughCanThrowAPartOfAShadow) {
  using Type = PhLightComponent3d::LightType;
  for (const float size : {0.0f, 0.2f}) {
    ShadowSceneFixture fixture(Type::Spot);
    lightFromTheLeft(fixture);
    fixture.light->setSourceRadius(size);
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setTransparent(true);
    fixture.blockerNode->getComponent<PhMeshRendererComponent3d>()
        ->setMaterialAt(0, material);
    FloorStrip strip(fixture, 1.4f, 0.3f);
    const auto see = [&](float &spread) {
      const std::vector<float> row = shares(fixture, strip);
      float sum = 0.0f, squares = 0.0f;
      for (const float each : row) {
        sum += each;
        squares += each * each;
      }
      const float count = static_cast<float>(std::max<size_t>(row.size(), 1));
      spread = std::sqrt(
          std::max(squares / count - sum * sum / (count * count), 0.0f));
      return row.empty() ? -1.0f : sum / count;
    };
    float spread = 0.0f;
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.4f));
    const float solid = see(spread);
    if (solid < 0.0f)
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_LT(solid, 0.02f);
    material->setTranslucentShadow(true);
    EXPECT_NEAR(see(spread), 0.6f, 0.03f) << size;
    EXPECT_LT(spread, 0.1f) << size;
    // It is drawn again when that changes.
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.8f));
    EXPECT_NEAR(see(spread), 0.2f, 0.03f) << size;
    // Glass, that is all there and lets most of it through.
    material->setTransparent(false);
    material->setTransmissionWeight(0.75f);
    EXPECT_NEAR(see(spread), 0.75f, 0.03f) << size;
    material->setTranslucentShadow(false);
    EXPECT_LT(see(spread), 0.02f) << size;
  }
}

// A finer map has a narrower edge.
TEST_F(PhShadowRender, AFinerMapHasASharperShadow) {
  float widths[2] = {};
  for (const int pixels : {512, 4096}) {
    ShadowSceneFixture fixture;
    const float at = lightFromTheLeft(fixture);
    fixture.light->setShadowResolution(pixels);
    FloorStrip strip(fixture, at, 0.5f);
    const std::vector<float> row = shares(fixture, strip);
    if (row.empty())
      GTEST_SKIP() << "offscreen render unavailable";
    widths[pixels == 512 ? 0 : 1] = between(row);
  }
  EXPECT_LT(widths[1], widths[0] * 0.3f);
}

// Of a lamp with a size, a smooth floor shows a larger highlight, and no more
// light.
TEST_F(PhShadowRender, ALargerLampHasALargerHighlight) {
  ShadowSceneFixture fixture(PhLightComponent3d::LightType::Point);
  // Out of the light's way, and of the picture.
  fixture.blockerNode->transform().setPosition({0.0f, -5.0f, 0.0f});
  auto *floor = fixture.scene.rootNode()
                    ->getChild(0)
                    ->getComponent<PhMeshRendererComponent3d>();
  auto metal = std::make_shared<PhPbrMaterial3dResource>();
  metal->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  metal->setBaseMetalness(1.0f);
  metal->setSpecularRoughness(0.25f);
  floor->setMaterialAt(0, metal);
  fixture.light->setIntensity(0.5f);
  FloorStrip strip(fixture, 0.0f, 8.0f);
  const std::vector<float> small = strip.take();
  if (small.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  fixture.light->setSourceRadius(1.5f);
  const std::vector<float> large = strip.take();
  // All of it, which is round.
  const auto all = [](const std::vector<float> &row) {
    float sum = 0.0f;
    for (size_t i = 0; i < row.size(); ++i)
      sum += row[i] * std::abs(static_cast<float>(i) - 127.5f);
    return sum;
  };
  EXPECT_LT(std::ranges::max(small), 0.95f);
  EXPECT_LT(std::ranges::max(large), std::ranges::max(small) * 0.6f);
  EXPECT_NEAR(all(large), all(small), all(small) * 0.2f);
}

// Every face has to work, not just the one the fixture happens to use.
//
// Rather than build six scenes and guess where to look in each, the whole
// arrangement -- floor, blocker, light, camera -- is rotated about the light so
// that a different face carries it each time. A rigid rotation cannot change
// what the camera sees, so the six frames have to come out identical, and a
// face whose frame is wrong is the one that differs.
//
// The blocker is moved off the axis first. Sitting on it, it lands at the
// middle of its face whichever way that face is turned, and an orientation
// error would be invisible -- which it was, until a deliberately broken face
// went unnoticed here.
TEST_F(PhShadowRender, PointLightShadowsOnEveryFace) {
  const PhVector3f axes[] = {{0, 1, 0},  {0, -1, 0}, {1, 0, 0},
                             {-1, 0, 0}, {0, 0, 1},  {0, 0, -1}};

  std::vector<std::vector<float>> frames;
  for (const auto &axis : axes) {
    // Takes +Y, the axis the fixture is built along, onto this one.
    const PhVector3f up(0.0f, 1.0f, 0.0f);
    PhQuaternionf rotation = PhQuaternionf::Identity();
    const float cosAngle = up.dot(axis);
    if (cosAngle < -0.999f) {
      rotation = PhQuaternionf(PhVector3f(1.0f, 0.0f, 0.0f),
                               std::numbers::pi_v<float>);
    } else if (cosAngle < 0.999f) {
      rotation = PhQuaternionf(up.cross(axis).normalized(),
                               std::acos(std::clamp(cosAngle, -1.0f, 1.0f)));
    }

    ShadowSceneFixture fixture(PhLightComponent3d::LightType::Point);
    fixture.blockerNode->transform().setPosition({1.2f, 2.0f, 0.7f});
    for (size_t i = 0; i < fixture.scene.rootNode()->childCount(); ++i) {
      auto *node = fixture.scene.rootNode()->getChild(i);
      node->transform().setPosition(rotation * node->transform().position());
      node->transform().setRotation(rotation * node->transform().rotation());
    }

    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(fixture.scene))
      GTEST_SKIP() << "offscreen render unavailable";
    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);

    std::vector<float> frame;
    frame.reserve(64 * 64);
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x)
        frame.push_back(image->getPixel(x, y).r);
    frames.push_back(std::move(frame));
  }

  ASSERT_EQ(frames.size(), std::size(axes));

  // There is a shadow to lose: some of the frame is much darker than the rest.
  const auto &reference = frames.front();
  const float brightest = *std::max_element(reference.begin(), reference.end());
  const float darkest = *std::min_element(reference.begin(), reference.end());
  ASSERT_GT(brightest, 0.2f) << "nothing is lit at all";
  ASSERT_LT(darkest, brightest * 0.5f) << "nothing is shadowed at all";

  for (size_t i = 1; i < frames.size(); ++i) {
    double difference = 0.0;
    for (size_t p = 0; p < reference.size(); ++p)
      difference += std::abs(frames[i][p] - reference[p]);
    difference /= static_cast<double>(reference.size());
    EXPECT_LT(difference, 0.02)
        << "the scene turned onto the light's (" << axes[i].x() << ", "
        << axes[i].y() << ", " << axes[i].z()
        << ") face does not look like the same scene";
  }
}

// Diagnostic: prints the frame as brightness so sample points can be chosen
// from what is actually on screen rather than from arithmetic in my head.
TEST_F(PhShadowRender, DISABLED_DumpBrightness) {
  for (auto type : {PhLightComponent3d::LightType::Spot,
                    PhLightComponent3d::LightType::Directional,
                    PhLightComponent3d::LightType::Point}) {
    ShadowSceneFixture fixture(type);
    PhScene3dRenderer renderer;
    renderer.setSize(128, 128);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    ASSERT_TRUE(renderer.render(fixture.scene));
    const PhImage *image = renderer.image();
    ASSERT_NE(image, nullptr);

    printf("=== %d ===\n", static_cast<int>(type));
    for (int y = 0; y < 128; y += 4) {
      printf("%3d ", y);
      for (int x = 0; x < 128; x += 2) {
        const float v = image->getPixel(x, y).r;
        printf("%c", v < 0.02f   ? ' '
                     : v < 0.15f ? '.'
                     : v < 0.4f  ? '-'
                     : v < 0.7f  ? '+'
                                 : '#');
      }
      printf("\n");
    }
  }
}
