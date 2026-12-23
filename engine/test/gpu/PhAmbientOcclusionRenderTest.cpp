#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhShadowCatcherMaterial3dResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr int kSize = 512;
constexpr float kStep = 1.0f / 255.0f;

class PhAmbientOcclusionRender : public ::testing::Test {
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

bool PhAmbientOcclusionRender::_engineReady = false;

// A floor (its top at y = 0) and a wall across it (its front at z = 0), looked
// at from in front and above, with light from all round and a lamp as good as
// out.
struct Room {
  static constexpr float kAmbient = 0.5f;

  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keep;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhLightComponent3d> lamp;
  std::shared_ptr<PhAmbientOcclusionComponent3d> occlusion;
  std::shared_ptr<PhLitMaterial3dResource> white =
      std::make_shared<PhLitMaterial3dResource>();

  explicit Room(bool withWall = true) {
    scene.setAmbientLight(PhColor(kAmbient, kAmbient, kAmbient, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    white->setSpecular(0.0f);
    auto *eye =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kSize, kSize});
    camera->setPerspective(50.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    lookFrom({0.0f, 3.0f, -4.0f});

    auto *lampNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Lamp"));
    lampNode->transform().setPosition({0.0f, 5.0f, -5.0f});
    lampNode->transform().lookAt(PhVector3f::Zero());
    lamp = std::make_shared<PhLightComponent3d>();
    // Without a lamp that is on, the view lights itself.
    lamp->setIntensity(1e-5f);
    lampNode->addComponent(lamp);

    occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
    scene.rootNode()
        ->addChild(std::make_unique<PhNode3d>("Occlusion"))
        ->addComponent(occlusion);

    box({0.0f, -0.5f, 0.0f}, {20.0f, 1.0f, 20.0f}, white);
    if (withWall)
      box({0.0f, 5.0f, 0.5f}, {20.0f, 10.0f, 1.0f}, white);
  }

  void lookFrom(const PhVector3f &from) {
    camera->node()->transform().setPosition(from);
    camera->node()->transform().lookAt(PhVector3f(0.0f, 0.3f, 0.0f));
  }

  PhMeshRendererComponent3d *box(const PhVector3f &at, const PhVector3f &size,
                                 std::shared_ptr<PhMaterial3dResource> of) {
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(size.x(), size.y(), size.z()));
    keep.push_back(mesh);
    keep.push_back(of);
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
    node->transform().setPosition(at);
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    node->addComponent(std::move(meshComponent));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    auto *drawn = renderer.get();
    renderer->setMaterialAt(0, std::move(of));
    node->addComponent(std::move(renderer));
    return drawn;
  }

  PhImage render(PhShadingMode mode = PhShadingMode::Full) {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
    renderer.setShadingMode(mode);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene) || !renderer.image())
      return {};
    const PhImage &drawn = *renderer.image();
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  }
  PhImage renderWithout() {
    occlusion->setEnabled(false);
    PhImage image = render();
    occlusion->setEnabled(true);
    return image;
  }

  PhColor at(const PhImage &image, const PhVector3f &world) const {
    const auto clip = camera->viewProjectionMatrix() *
                      PhVector4f(world.x(), world.y(), world.z(), 1.0f);
    const int x = int((clip(0) / clip(3) + 1.0f) * 0.5f * kSize);
    const int y = int((1.0f - clip(1) / clip(3)) * 0.5f * kSize);
    EXPECT_TRUE(x >= 0 && y >= 0 && x < kSize && y < kSize)
        << x << ", " << y << " is outside the picture";
    return image.getPixel(std::clamp(x, 0, kSize - 1),
                          std::clamp(y, 0, kSize - 1));
  }
  // How much of the light from all round gets there, when there is no other.
  float openAt(const PhImage &image, const PhVector3f &world) const {
    return std::pow(at(image, world).r, 2.2f) / kAmbient;
  }
};

int difference(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || a.width() != b.width() || a.height() != b.height())
    return 256;
  int most = 0;
  for (size_t i = 0; i < static_cast<size_t>(a.width()) * a.height() * 4; ++i)
    most = std::max(most, std::abs(int(a.data()[i]) - int(b.data()[i])));
  return most;
}

} // namespace

// Where a floor meets a wall half of the sky is gone, less further off, and
// nothing out of reach.
TEST_F(PhAmbientOcclusionRender, ACornerGetsHalfOfTheLight) {
  Room room;
  room.occlusion->setRadius(1.0f);
  const PhImage image = room.render();
  if (!image.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  // What rays a metre long find, as many as the light from there counts.
  const std::pair<float, float> traced[] = {{0.05f, 0.53f},
                                            {0.13f, 0.583f},
                                            {0.25f, 0.658f},
                                            {0.45f, 0.778f},
                                            {0.7f, 0.905f}};
  for (const auto &[away, open] : traced) {
    EXPECT_NEAR(room.openAt(image, {0.0f, 0.0f, -away}), open, 0.1f) << away;
    EXPECT_NEAR(room.openAt(image, {0.0f, away, 0.0f}), open, 0.1f) << away;
  }
  for (const float x : {-1.0f, 0.0f, 0.7f}) {
    EXPECT_NEAR(room.openAt(image, {x, 0.0f, -1.3f}), 1.0f, 0.025f);
    EXPECT_NEAR(room.openAt(image, {x, 1.3f, 0.0f}), 1.0f, 0.025f);
  }
}

// Metres, from near and from far.
TEST_F(PhAmbientOcclusionRender, ReachesSoManyMetres) {
  Room room;
  const auto dark = [&](float away) {
    return 1.0f - room.openAt(room.render(), {0.0f, 0.0f, -away});
  };
  if (!room.render().isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  room.occlusion->setRadius(0.3f);
  EXPECT_GT(dark(0.12f), 0.08f);
  EXPECT_LT(dark(0.4f), 0.02f);
  room.occlusion->setRadius(0.9f);
  EXPECT_GT(dark(0.4f), 0.08f);
  const float near = dark(0.4f);
  room.lookFrom({0.0f, 5.0f, -6.6f});
  EXPECT_NEAR(dark(0.4f), near, 0.06f);
}

// Nothing stands on it: as it was, whatever angle it is seen at.
TEST_F(PhAmbientOcclusionRender, AFlatFloorIsAsItWas) {
  Room room(false);
  const PhImage without = room.renderWithout();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(without, room.render()), 3);
  room.lookFrom({0.0f, 0.5f, -4.0f});
  // But for its far edge, where there is no more of it to go by.
  const PhImage low = room.render(), lowWithout = room.renderWithout();
  for (const float away : {-3.0f, -1.0f, 2.0f, 6.0f})
    EXPECT_NEAR(room.at(low, {0.0f, 0.0f, away}).r,
                room.at(lowWithout, {0.0f, 0.0f, away}).r, 5 * kStep)
        << away;
}

TEST_F(PhAmbientOcclusionRender, WhatGlowsIsAsBright) {
  Room room;
  room.white->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  room.white->setEmissionColor(PhColor(0.4f, 0.5f, 0.6f, 1.0f));
  room.white->setEmissionLuminance(1.0f);
  const PhImage without = room.renderWithout();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(room.at(without, {0.0f, 0.0f, -0.05f}).b, 0.5f);
  EXPECT_EQ(difference(without, room.render()), 0);
}

TEST_F(PhAmbientOcclusionRender, TheLampsLightIsLeftAsMuchAsSaid) {
  Room room;
  room.scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  room.lamp->setIntensity(0.6f);
  const PhVector3f corner(0.0f, 0.0f, -0.05f);
  const PhImage without = room.renderWithout();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  room.occlusion->setDirectLight(0.0f);
  EXPECT_EQ(difference(without, room.render()), 0);
  const float lit = std::pow(room.at(without, corner).r, 2.2f);
  const auto left = [&](float share) {
    room.occlusion->setDirectLight(share);
    return std::pow(room.at(room.render(), corner).r, 2.2f) / lit;
  };
  const float all = left(1.0f);
  EXPECT_LT(all, 0.7f);
  EXPECT_NEAR(1.0f - left(0.5f), (1.0f - all) * 0.5f, 0.03f);
}

TEST_F(PhAmbientOcclusionRender, IsAsStrongAsSaid) {
  Room room;
  const PhVector3f corner(0.0f, 0.0f, -0.1f);
  const PhImage once = room.render();
  if (!once.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  room.occlusion->setIntensity(2.0f);
  const float open = room.openAt(once, corner);
  EXPECT_NEAR(room.openAt(room.render(), corner), open * open, 0.04f);
  room.occlusion->setIntensity(0.0f);
  EXPECT_EQ(difference(room.renderWithout(), room.render()), 0);
}

// Every way a view is drawn has the same dark corner.
TEST_F(PhAmbientOcclusionRender, InEveryKindOfView) {
  const auto draw = [](bool msaa, bool bends) {
    Room room;
    auto target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kSize, kSize);
    target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    room.camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    room.camera->setAntiAliasing(msaa
                                     ? PhCameraComponent3d::AntiAliasing::MSAA4x
                                     : PhCameraComponent3d::AntiAliasing::None);
    if (bends) {
      room.camera->setDistortion(PhLensDistortion::BrownConrady);
      room.camera->setDistortionCoefficients({0.01f, 0.0f, 0.0f, 0.0f, 0.0f});
      room.camera->setDrawDistortion(true);
    }
    room.scene.load();
    room.render();
    const auto image = target->acquireImage();
    PhImage copy;
    if (image && image->isValid()) {
      copy = PhImage(kSize, kSize, PhPixelFormat::RGBA8);
      std::memcpy(copy.data(), image->data(), size_t(kSize) * kSize * 4);
    }
    return copy;
  };
  Room room;
  // As the camera's texture is graded, so only against each other.
  const auto shade = [&](const PhImage &image, float away) {
    return room.at(image, {0.0f, 0.0f, -away}).r;
  };
  const PhImage plain = draw(false, false);
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(shade(plain, 0.05f), shade(plain, 1.0f) - 0.08f);
  for (const bool msaa : {false, true})
    for (const bool bends : {false, true}) {
      const PhImage other = draw(msaa, bends);
      ASSERT_TRUE(other.isValid());
      for (const float away : {0.05f, 0.1f, 0.25f, 0.7f})
        EXPECT_NEAR(shade(other, away), shade(plain, away), 0.02f)
            << away << (msaa ? " msaa" : "") << (bends ? " bends" : "");
    }

  const float open = room.openAt(room.render(), {0.0f, 0.0f, -0.1f});
  room.camera->setOrthographic(-2.0f, 2.0f, -2.0f, 2.0f, 0.1f, 100.0f);
  const PhImage flat = room.render();
  EXPECT_NEAR(room.openAt(flat, {0.0f, 0.0f, -0.1f}), open, 0.08f);
  EXPECT_NEAR(room.openAt(flat, {0.0f, 0.0f, -1.0f}), 1.0f, 0.025f);
}

// A pane keeps no light out, and is not darkened by the corner behind it.
TEST_F(PhAmbientOcclusionRender, WhatIsSeenThroughKeepsNoneOut) {
  Room room(false);
  auto glass = std::make_shared<PhLitMaterial3dResource>();
  glass->setSpecular(0.0f);
  glass->setTransparent(true);
  glass->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  room.box({0.0f, 1.0f, 0.5f}, {4.0f, 2.0f, 1.0f}, glass);
  const PhImage without = room.renderWithout();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(without, room.render()), 3);

  Room behind;
  glass->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  behind.box({0.0f, 1.2f, -2.0f}, {2.0f, 1.0f, 0.02f}, glass);
  const PhImage with = behind.render();
  // Over the corner of the room, seen from the camera.
  EXPECT_NEAR(behind.openAt(with, {0.0f, 1.45f, -2.01f}), 1.0f, 0.025f);
}

// Told to throw no shadow, a thing still stands there.
TEST_F(PhAmbientOcclusionRender, WhatCastsNoShadowStillKeepsLightOut) {
  Room room(false);
  auto *box = room.box({0.0f, 0.5f, 0.5f}, {2.0f, 1.0f, 1.0f}, room.white);
  const PhImage casting = room.render();
  if (!casting.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LT(room.openAt(casting, {0.0f, 0.0f, -0.05f}), 0.75f);
  box->setCastShadows(false);
  EXPECT_EQ(difference(casting, room.render()), 0);
}

// The PBR material's own occlusion and the view's are of the same creases: the
// darker one, not both.
TEST_F(PhAmbientOcclusionRender, TheDarkerOfTheMaterialsAndTheViews) {
  Room room(false);
  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  room.box({0.0f, 5.0f, 0.5f}, {20.0f, 10.0f, 1.0f}, pbr);
  const PhVector3f crease(0.0f, 0.05f, 0.0f), open(0.0f, 1.2f, 0.0f);
  const PhImage plain = room.render();
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  pbr->setGeometryOcclusion(0.8f);
  const PhImage with = room.render();
  EXPECT_NEAR(room.at(with, crease).r, room.at(plain, crease).r, 2 * kStep);
  EXPECT_NEAR(std::pow(room.at(with, open).r / room.at(plain, open).r, 2.2f),
              0.8f, 0.02f);
}

// What stands on a real floor darkens it, and nothing else does.
TEST_F(PhAmbientOcclusionRender, OnAShadowCatcher) {
  Room room(false);
  auto catcher = std::make_shared<PhShadowCatcherMaterial3dResource>();
  room.box({0.0f, 0.01f, 0.0f}, {19.0f, 0.02f, 19.0f}, catcher);
  room.box({0.0f, 0.52f, 0.5f}, {2.0f, 1.0f, 1.0f}, room.white);
  const PhImage without = room.renderWithout();
  if (!without.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const PhVector3f contact(0.0f, 0.02f, -0.05f), away(0.0f, 0.02f, -1.2f);
  const PhImage with = room.render();
  EXPECT_EQ(room.at(without, contact).a, 0.0f);
  EXPECT_GT(room.at(with, contact).a, 0.12f);
  EXPECT_LE(room.at(with, away).a, 0.015f);
}

TEST_F(PhAmbientOcclusionRender, NotInASimplerView) {
  Room room;
  const PhImage with = room.render(PhShadingMode::Simple);
  if (!with.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  room.occlusion->setEnabled(false);
  EXPECT_EQ(difference(with, room.render(PhShadingMode::Simple)), 0);
}
