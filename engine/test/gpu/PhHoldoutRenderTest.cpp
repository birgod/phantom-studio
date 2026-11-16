#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhHoldoutMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhShadowCatcherMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// CG meeting a real picture: what stands in for something real hides the CG
// behind it and leaves a hole, and takes the CG's shadow as a veil. Read as the
// picture a layer gets: colour and how much of it covers what is behind.
namespace {

constexpr int kWidth = 320;
constexpr int kHeight = 180;
constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;

class PhHoldoutRender : public ::testing::Test {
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

bool PhHoldoutRender::_ready = false;

using Pixel = std::array<int, 4>;

struct Stage {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keep;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhRenderTextureResource> target;
  PhNode3d *cameraNode = nullptr;
  PhImage image{kWidth, kHeight, PhPixelFormat::RGBA8};

  Stage() {
    // Nothing behind: what a layer over a frame would be given.
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    camera = std::make_shared<PhCameraComponent3d>();
    camera->setResolution({kWidth, kHeight});
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kWidth, kHeight);
    target->enable();
    target->postProcessChain().setToneMapping(PhToneMapping::None);
    target->postProcessChain().setFxaaEnabled(false);
    camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    cameraNode->addComponent(camera);
  }

  PhNode3d *box(const char *name, const PhVector3f &at, const PhVector3f &size,
                std::shared_ptr<PhMaterial3dResource> material) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()));
    keep.push_back(mesh);
    keep.push_back(material);
    auto nodeOwned = std::make_unique<PhNode3d>(name);
    auto *node = nodeOwned.get();
    node->transform().setPosition(at);
    scene.getRootNode()->addChild(std::move(nodeOwned));
    auto component = std::make_shared<PhMeshComponent3d>();
    component->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(component));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
    return node;
  }

  static std::shared_ptr<PhUnlitMaterial3dResource>
  colour(float r, float g, float b, float a = 1.0f) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(r, g, b, a));
    material->setTransparent(a < 1.0f);
    return material;
  }

  void sun(const Eigen::Quaternionf &turn, float intensity) {
    auto nodeOwned = std::make_unique<PhNode3d>("Sun");
    auto *node = nodeOwned.get();
    node->transform().setRotation(PhQuaternionf(turn));
    scene.getRootNode()->addChild(std::move(nodeOwned));
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setIntensity(intensity);
    light->setCastShadows(true);
    node->addComponent(std::move(light));
  }

  bool draw() {
    // What draws target textures: a view of anything else.
    auto *other =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Other"));
    auto viewer = std::make_shared<PhCameraComponent3d>();
    viewer->setPerspective(50.0f, 0.1f, 50.0f);
    other->addComponent(viewer);
    PhScene3dRenderer renderer;
    renderer.setSize(8, 8);
    if (!renderer.isReady() || !renderer.render(scene, *viewer))
      return false;
    auto *gs = PhEngine::getInstance().findSubsystem<PhGpuServer>();
    auto cb = gs->getDevice()->acquireCommandBuffer();
    PhGpuTexture *color = target->getColorTarget();
    return color && color->download(*cb, image.data());
  }

  Pixel at(int x, int y) const {
    const uint8_t *p = image.data() + (static_cast<size_t>(y) * kWidth + x) * 4;
    return {p[0], p[1], p[2], p[3]};
  }
  // Where a point of the scene lands.
  Pixel atWorld(const PhVector3f &point) const {
    const Eigen::Vector4f clip =
        camera->getViewProjectionMatrix(static_cast<float>(kWidth) / kHeight)
            .toEigen() *
        Eigen::Vector4f(point.x(), point.y(), point.z(), 1.0f);
    const float x = clip.x() / clip.w();
    const float y = clip.y() / clip.w();
    return at(static_cast<int>((x * 0.5f + 0.5f) * kWidth),
              static_cast<int>((0.5f - y * 0.5f) * kHeight));
  }
};

} // namespace

// The stand-in hides CG behind it, and the hole it leaves is really
// transparent.
TEST_F(PhHoldoutRender, AHoldoutHidesTheCgBehindItAndLeavesAHole) {
  Stage stage;
  stage.box("CG", {0.0f, 0.0f, 8.0f}, {6.0f, 3.0f, 0.1f},
            Stage::colour(1.0f, 0.0f, 0.0f));
  stage.box("Real", {0.0f, 0.0f, 5.0f}, {1.0f, 1.0f, 0.1f},
            std::make_shared<PhHoldoutMaterial3dResource>());
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";

  const Pixel hole = stage.atWorld({0.0f, 0.0f, 5.0f});
  EXPECT_EQ(hole[3], 0) << "the frame would not show through";
  EXPECT_EQ(hole[0], 0);
  const Pixel beside = stage.atWorld({2.0f, 0.0f, 8.0f});
  EXPECT_EQ(beside[3], 255);
  EXPECT_GT(beside[0], 250);
  const Pixel nothing = stage.at(2, 2);
  EXPECT_EQ(nothing[3], 0);
}

// CG in front of the stand-in is untouched: a hole is only behind.
TEST_F(PhHoldoutRender, CgInFrontOfAHoldoutStays) {
  Stage stage;
  stage.box("Real", {0.0f, 0.0f, 8.0f}, {6.0f, 3.0f, 0.1f},
            std::make_shared<PhHoldoutMaterial3dResource>());
  stage.box("CG", {0.0f, 0.0f, 5.0f}, {1.0f, 1.0f, 0.1f},
            Stage::colour(0.0f, 1.0f, 0.0f));
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";
  const Pixel front = stage.atWorld({0.0f, 0.0f, 5.0f});
  EXPECT_EQ(front[3], 255);
  EXPECT_GT(front[1], 250);
  EXPECT_EQ(stage.atWorld({2.0f, 0.0f, 8.0f})[3], 0);
}

// Glass in front of the stand-in: its own coverage over the hole, not more.
TEST_F(PhHoldoutRender, TransparentCgOverAHoleKeepsItsOwnCoverage) {
  Stage stage;
  stage.box("Real", {0.0f, 0.0f, 8.0f}, {6.0f, 3.0f, 0.1f},
            std::make_shared<PhHoldoutMaterial3dResource>());
  // One face of it: a box's two would be two layers of glass.
  auto glass = Stage::colour(0.0f, 1.0f, 0.0f, 0.5f);
  glass->setDoubleSided(false);
  stage.box("Glass", {0.0f, 0.0f, 5.0f}, {1.0f, 1.0f, 0.1f}, glass);
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";
  const Pixel pane = stage.atWorld({0.0f, 0.0f, 5.0f});
  EXPECT_NEAR(pane[3], 128, 3);
  EXPECT_GT(pane[1], 245) << "straight colour, as a layer takes it";
}

namespace {

// A floor at y = 0 seen from up and back, a box on it, and a sun low enough
// over to the right to throw the box's shadow sideways where the camera sees
// it.
struct FloorStage : Stage {
  std::shared_ptr<PhShadowCatcherMaterial3dResource> floor =
      std::make_shared<PhShadowCatcherMaterial3dResource>();
  static constexpr float kSunHeight = 60.0f;
  static constexpr float kSunIntensity = 2.0f;

  FloorStage(bool withCaster = true) {
    cameraNode->transform().setPosition(PhVector3f(0.0f, 4.0f, -8.0f));
    cameraNode->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
        Eigen::AngleAxisf(26.565f * kRadian, Eigen::Vector3f::UnitX()))));
    box("Floor", {0.0f, -0.05f, 0.0f}, {40.0f, 0.1f, 40.0f}, floor);
    if (withCaster)
      box("Caster", {0.0f, 1.0f, 0.0f}, {1.0f, 2.0f, 1.0f},
          Stage::colour(0.2f, 0.4f, 1.0f));
    // Light travelling to +x and down.
    sun(Eigen::Quaternionf(
            Eigen::AngleAxisf(90.0f * kRadian, Eigen::Vector3f::UnitY()) *
            Eigen::AngleAxisf(kSunHeight * kRadian, Eigen::Vector3f::UnitX())),
        kSunIntensity);
  }

  // The veil a surface gets with `ambient` left when the sun is off it.
  static int expectedAlpha(float ambient, float strength = 1.0f) {
    const float direct = kSunIntensity * std::sin(kSunHeight * kRadian);
    const float ratio = ambient / (ambient + direct);
    const float remaining = 1.0f + (ratio - 1.0f) * strength;
    return static_cast<int>(
        std::lround(255.0f * (1.0f - std::pow(remaining, 1.0f / 2.2f))));
  }
};

const PhVector3f kInShadow(1.1f, 0.0f, 0.0f);
const PhVector3f kInLight(-3.0f, 0.0f, 0.0f);

} // namespace

TEST_F(PhHoldoutRender, ACatcherIsAHoleExceptWhereTheShadowFalls) {
  FloorStage stage;
  stage.scene.setAmbientLight(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_EQ(stage.atWorld(kInLight)[3], 0)
      << "an unshadowed floor must not touch the frame";
  const Pixel shadow = stage.atWorld(kInShadow);
  EXPECT_NEAR(shadow[3], FloorStage::expectedAlpha(0.3f), 3)
      << "as dark as the light it lost, encoded as the frame is";
  EXPECT_EQ(shadow[0], 0) << "a shadow is black unless told otherwise";
  // The CG itself is there, over the floor.
  const Pixel caster = stage.atWorld({0.0f, 1.0f, -0.5f});
  EXPECT_EQ(caster[3], 255);
  EXPECT_GT(caster[2], 240);
  EXPECT_LT(caster[0], 100);
}

TEST_F(PhHoldoutRender, StrengthAndColourShapeTheShadow) {
  FloorStage stage;
  stage.scene.setAmbientLight(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
  stage.floor->setShadowStrength(0.5f);
  stage.floor->setShadowColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";
  const Pixel shadow = stage.atWorld(kInShadow);
  EXPECT_NEAR(shadow[3], FloorStage::expectedAlpha(0.3f, 0.5f), 3);
  EXPECT_GT(shadow[0], 240) << "the colour, straight";
  EXPECT_EQ(shadow[1], 0);
}

// The stand-in of something real that already throws its shadow in the frame:
// told not to cast, it adds none to the floor -- at once, past the cached
// shadow map.
TEST_F(PhHoldoutRender, WhatIsToldNotToCastLeavesNoShadow) {
  FloorStage stage(false);
  stage.scene.setAmbientLight(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
  PhNode3d *real = stage.box("Real", {0.0f, 1.0f, 0.0f}, {1.0f, 2.0f, 1.0f},
                             std::make_shared<PhHoldoutMaterial3dResource>());
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_NEAR(stage.atWorld(kInShadow)[3], FloorStage::expectedAlpha(0.3f), 3)
      << "casting, as anything does until told otherwise";

  real->getComponent<PhMeshRendererComponent3d>()->setCastShadows(false);
  ASSERT_TRUE(stage.draw());
  EXPECT_EQ(stage.atWorld(kInShadow)[3], 0);

  real->getComponent<PhMeshRendererComponent3d>()->setCastShadows(true);
  ASSERT_TRUE(stage.draw());
  EXPECT_NEAR(stage.atWorld(kInShadow)[3], FloorStage::expectedAlpha(0.3f), 3);
}

// Full darkness with no ambient at all: the frame goes black there.
TEST_F(PhHoldoutRender, WithNothingElseLightingItTheShadowIsBlack) {
  FloorStage stage;
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(stage.atWorld(kInShadow)[3], 255);
}

// A catcher nothing shadows hides CG below it and shows nothing itself.
TEST_F(PhHoldoutRender, ACatcherWithNoShadowOnItIsAHoleEverywhere) {
  FloorStage stage(false);
  stage.scene.setAmbientLight(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
  stage.box("Below", {0.0f, -2.0f, 0.0f}, {4.0f, 0.1f, 4.0f},
            Stage::colour(1.0f, 1.0f, 1.0f));
  if (!stage.draw())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(stage.atWorld({0.0f, 0.0f, 0.0f})[3], 0);
  EXPECT_EQ(stage.atWorld(kInLight)[3], 0);
}
