#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// Light that comes out beside where it went in, held against the light that
// went in, spread here by the same law.
namespace {

constexpr int kSize = 192;
constexpr float kEye = -5.0f; // on z, looking along it
const float kTan = std::tan(30.0f * std::numbers::pi_v<float> / 180.0f);

using AntiAliasing = PhCameraComponent3d::AntiAliasing;

class PhSubsurfaceRender : public ::testing::Test {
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

bool PhSubsurfaceRender::_engineReady = false;

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhLightComponent3d> lamp;

  Stage() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    auto *eye = add("Camera");
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 0.0f, kEye});
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    lamp = std::make_shared<PhLightComponent3d>();
    lamp->setLightType(PhLightComponent3d::LightType::Directional);
    lamp->setIntensity(2.0f);
    lamp->setCastShadows(false);
    auto *node = add("Lamp");
    node->addComponent(lamp);
    node->transform().setPosition({0.0f, 0.0f, -8.0f});
    node->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  // Lights a round part of the wall whose rim goes through the middle of the
  // picture, almost straight, and is sharp.
  void halfLit() {
    lamp->setLightType(PhLightComponent3d::LightType::Spot);
    lamp->setIntensity(100.0f);
    lamp->setRange(60.0f);
    // From its middle to its side.
    lamp->setSpotAngle(45.0f);
    lamp->setInnerSpotAngle(45.0f);
    lamp->node()->transform().setPosition({-8.0f, 0.0f, -8.0f});
    lamp->node()->transform().lookAt(PhVector3f(-8.0f, 0.0f, 0.0f));
  }
  static PhRef<PhMesh3dResource> boxOf(const PhVector3f &sides) {
    return PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z())));
  }
  // Its front at `z`.
  PhNode3d *box(const PhVector3f &sides, float z,
                std::shared_ptr<PhSurfaceMaterial3dResource> material,
                bool asCopy = false) {
    auto *node = add("Box");
    if (asCopy) {
      auto copies = std::make_shared<PhMeshCopiesComponent3d>();
      copies->setMesh(boxOf(sides));
      copies->setMaterials({std::move(material)});
      copies->change(&PhMeshCopySettings::gridCount, PhVector3i(1, 1, 1),
                     "gridCount");
      node->addComponent(copies);
    } else {
      auto shape = std::make_shared<PhMeshComponent3d>();
      shape->setMesh(boxOf(sides));
      node->addComponent(shape);
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, std::move(material));
      node->addComponent(renderer);
    }
    node->transform().setPosition({0.0f, 0.0f, z + sides.z() * 0.5f});
    return node;
  }

  PhImage draw() {
    scene.advanceContent(1.0);
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(scene.clearColor());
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
};

const PhColor kFlesh(0.8f, 0.6f, 0.5f, 1.0f);
constexpr float kRadius = 0.3f;
const PhColor kScale(1.0f, 0.5f, 0.25f, 1.0f);

// Of one colour whichever way the light goes.
std::shared_ptr<PhPbrMaterial3dResource> flesh(float weight) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(kFlesh);
  material->setSpecularRoughness(1.0f);
  material->setSpecularWeight(0.0f);
  material->setSubsurfaceWeight(weight);
  material->setSubsurfaceColor(kFlesh);
  material->setSubsurfaceRadius(kRadius);
  material->setSubsurfaceRadiusScale(kScale);
  return material;
}

const uint8_t *at(const PhImage &image, int x, int y) {
  return image.data() + (static_cast<size_t>(y) * image.width() + x) * 4;
}
int apart(const uint8_t *a, const uint8_t *b) {
  return std::max({std::abs(int(a[0]) - b[0]), std::abs(int(a[1]) - b[1]),
                   std::abs(int(a[2]) - b[2])});
}
int difference(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || !b.isValid())
    return 256;
  int most = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      most = std::max(most, apart(at(a, x, y), at(b, x, y)));
  return most;
}
double linear(uint8_t value) { return std::pow(value / 255.0, 2.2); }

} // namespace

// Where it is lit alike all over, as much comes out as goes in.
TEST_F(PhSubsurfaceRender, EvenLightStaysAsItIs) {
  for (const auto samples : {AntiAliasing::None, AntiAliasing::MSAA4x}) {
    PhImage drawn[2];
    for (int with = 0; with < 2; ++with) {
      Stage stage;
      stage.camera->setAntiAliasing(samples);
      stage.box({9.0f, 9.0f, 0.5f}, 0.0f, flesh(static_cast<float>(with)));
      drawn[with] = stage.draw();
    }
    if (!drawn[0].isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_GT(at(drawn[0], kSize / 2, kSize / 2)[0], 60);
    EXPECT_LE(difference(drawn[0], drawn[1]), 2);
  }
}

// Across the rim of a light: each colour as wide as it goes.
TEST_F(PhSubsurfaceRender, ARimIsSoftByEachColoursWay) {
  PhImage drawn[2];
  for (int with = 0; with < 2; ++with) {
    Stage stage;
    stage.halfLit();
    stage.box({12.0f, 12.0f, 0.5f}, 0.0f, flesh(static_cast<float>(with)));
    drawn[with] = stage.draw();
  }
  if (!drawn[0].isValid() || !drawn[1].isValid())
    GTEST_SKIP() << "offscreen render unavailable";

  const double metre = 0.5 * kSize / (kTan * -kEye); // in pixels
  const float colors[] = {kFlesh.r, kFlesh.g, kFlesh.b};
  const float scales[] = {kScale.r, kScale.g, kScale.b};
  constexpr int kRows = 12;
  for (int channel = 0; channel < 3; ++channel) {
    SCOPED_TRACE(channel);
    const auto row = [&](const PhImage &image, int x) {
      double sum = 0.0;
      for (int y = 0; y < kRows; ++y)
        sum += linear(at(image, x, kSize / 2 - kRows / 2 + y)[channel]);
      return sum / kRows;
    };
    const double color = colors[channel];
    const double off = color - 0.8;
    const double length =
        kRadius * scales[channel] / (1.9 - color + 3.5 * off * off);
    // What of the light at one line comes out this far beside it.
    std::vector<double> spread(kSize);
    double all = 0.0;
    for (int i = 0; i < kSize; ++i) {
      const double beside = i / metre;
      constexpr int kSteps = 4000;
      const double reach = 30.0 * length;
      for (int k = 0; k < kSteps; ++k) {
        // The middle of the first line is where it is steep.
        double part = 0.0;
        for (int j = 0; j < 8; ++j) {
          const double x = beside + ((j + 0.5) / 8 - 0.5) / metre;
          const double r = std::hypot(x, (k + 0.5) / kSteps * reach) / length;
          part += (std::exp(-r) + std::exp(-r / 3.0)) / r / 8.0;
        }
        spread[i] += part;
      }
      all += i ? 2.0 * spread[i] : spread[i];
    }
    double brightest = 0.0, worst = 0.0, moved = 0.0;
    for (int x = 0; x < kSize; ++x)
      brightest = std::max(brightest, row(drawn[0], x));
    ASSERT_GT(brightest, 0.1);
    for (int x = 40; x < kSize - 40; ++x) {
      double expected = 0.0;
      for (int from = 0; from < kSize; ++from)
        expected += row(drawn[0], from) * spread[std::abs(from - x)] / all;
      const double is = row(drawn[1], x);
      worst = std::max(worst, std::abs(is - expected) / brightest);
      moved = std::max(moved, std::abs(is - row(drawn[0], x)) / brightest);
    }
    EXPECT_LT(worst, 0.06);
    EXPECT_GT(moved, 0.2) << "nothing was spread";
  }
}

// What stands well before something lit gets none of its light.
TEST_F(PhSubsurfaceRender, WhatIsFarBehindGivesNothing) {
  Stage stage;
  stage.lamp->setAffects(2);
  stage.box({9.0f, 9.0f, 0.5f}, 3.0f, flesh(1.0f))->setLayer(2);
  stage.box({1.0f, 1.0f, 0.2f}, 0.0f, flesh(1.0f))->setLayer(1);
  const PhImage drawn = stage.draw();
  if (!drawn.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(at(drawn, 20, kSize / 2)[0], 60);
  for (int x = kSize / 2 - 12; x < kSize / 2 + 12; ++x)
    EXPECT_LT(linear(at(drawn, x, kSize / 2)[0]),
              0.02 * linear(at(drawn, 20, kSize / 2)[0]));
}

TEST_F(PhSubsurfaceRender, CopiesAreAsTheMeshIs) {
  PhImage drawn[2];
  for (int as = 0; as < 2; ++as) {
    Stage stage;
    stage.halfLit();
    stage.box({12.0f, 12.0f, 0.5f}, 0.0f, flesh(1.0f), as == 1);
    drawn[as] = stage.draw();
  }
  if (!drawn[0].isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(at(drawn[0], 20, kSize / 2)[0], 60);
  EXPECT_LE(difference(drawn[0], drawn[1]), 1);
}

// Metal has no inside, and what does not scatter is as it was beside what
// does.
TEST_F(PhSubsurfaceRender, MetalAndTheRestStayAsTheyAre) {
  PhImage drawn[2];
  for (int with = 0; with < 2; ++with) {
    Stage stage;
    stage.halfLit();
    auto metal = flesh(static_cast<float>(with));
    metal->setBaseMetalness(1.0f);
    metal->setSpecularRoughness(0.5f);
    stage.box({12.0f, 12.0f, 0.5f}, 0.0f, metal);
    stage.box({2.0f, 1.0f, 0.5f}, -0.6f, flesh(0.0f));
    drawn[with] = stage.draw();
  }
  if (!drawn[0].isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(drawn[0], drawn[1]), 1);
}

// A leaf with a light behind it: as bright as paper of its colour with the
// light before it, by how much of it goes on. The shadow it casts is not on
// itself.
TEST_F(PhSubsurfaceRender, AThinSheetShinesFromBehind) {
  using Type = PhLightComponent3d::LightType;
  const auto look = [](Type type, float side, bool shadows, bool thin,
                       float onward, bool hidden) {
    Stage stage;
    const bool isSun = type == Type::Directional;
    stage.lamp->setLightType(type);
    stage.lamp->setCastShadows(shadows);
    stage.lamp->setRange(100.0f);
    stage.lamp->setAreaWidth(2.0f);
    stage.lamp->setAreaHeight(2.0f);
    stage.lamp->setIntensity(isSun                     ? 2.0f
                             : type == Type::Rectangle ? 60.0f
                                                       : 60.0f);
    stage.lamp->node()->transform().setPosition({1.5f, 0.0f, side * 6.0f});
    stage.lamp->node()->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto material = flesh(thin ? 1.0f : 0.0f);
    material->setGeometryThinWalled(thin);
    material->setSubsurfaceScatterAnisotropy(onward);
    material->setDoubleSided(true);
    auto *node = stage.add("Sheet");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeQuadGeometry(9.0f, 9.0f))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
    if (hidden)
      stage.box({4.0f, 4.0f, 0.2f}, side * 1.0f, flesh(0.0f));
    return stage.draw();
  };
  const auto row = [](const PhImage &image, int x, int channel) {
    return linear(at(image, x, kSize / 2)[channel]);
  };
  for (const Type type : {Type::Directional, Type::Point, Type::Rectangle})
    for (const bool shadows : {false, true}) {
      SCOPED_TRACE(testing::Message()
                   << int(type) << (shadows ? " casts" : ""));
      const PhImage paper = look(type, -1.0f, shadows, false, 0.0f, false);
      if (!paper.isValid())
        GTEST_SKIP() << "offscreen render unavailable";
      const PhImage whole = look(type, 1.0f, shadows, true, 1.0f, false);
      const PhImage half = look(type, 1.0f, shadows, true, 0.0f, false);
      const PhImage none = look(type, 1.0f, shadows, true, -1.0f, false);
      const PhImage thick = look(type, 1.0f, shadows, false, 1.0f, false);
      const PhImage before = look(type, -1.0f, shadows, true, 0.0f, false);
      ASSERT_GT(row(paper, kSize / 2, 0), 0.1);
      ASSERT_LT(row(paper, kSize / 2, 0), 0.95);
      for (const int x : {30, 70, kSize / 2, 130, 160})
        for (int channel = 0; channel < 3; ++channel) {
          const double is = row(paper, x, channel);
          EXPECT_NEAR(row(whole, x, channel), is, is * 0.03);
          EXPECT_NEAR(row(half, x, channel), is * 0.5, is * 0.03);
          EXPECT_NEAR(row(before, x, channel), is * 0.5, is * 0.03);
          EXPECT_LT(row(none, x, channel), 0.001);
          EXPECT_LT(row(thick, x, channel), 0.001);
        }
      if (shadows) {
        const PhImage hidden = look(type, 1.0f, true, true, 1.0f, true);
        EXPECT_LT(row(hidden, kSize / 2, 0), 0.01) << "something is between";
      }
    }
}

// Whichever way it goes on, none of the light that is all round is lost.
TEST_F(PhSubsurfaceRender, AThinSheetKeepsNoneOfTheLightAllRound) {
  for (const float onward : {-1.0f, 0.0f, 0.6f, 1.0f}) {
    SCOPED_TRACE(onward);
    PhImage drawn[2];
    for (int thin = 0; thin < 2; ++thin) {
      Stage stage;
      stage.lamp->setIntensity(0.0f);
      stage.scene.setAmbientLight(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
      auto material = flesh(static_cast<float>(thin));
      material->setGeometryThinWalled(true);
      material->setSubsurfaceScatterAnisotropy(onward);
      stage.box({9.0f, 9.0f, 0.5f}, 0.0f, material);
      drawn[thin] = stage.draw();
    }
    if (!drawn[0].isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    EXPECT_GT(at(drawn[0], kSize / 2, kSize / 2)[0], 60);
    EXPECT_LE(difference(drawn[0], drawn[1]), 1);
  }
}

// Wax before a light: each colour comes through as far as it goes, by what the
// fit has go further than the wax is thick.
TEST_F(PhSubsurfaceRender, LightComesThroughSomethingThick) {
  using Type = PhLightComponent3d::LightType;
  const float colors[] = {kFlesh.r, kFlesh.g, kFlesh.b};
  const float scales[] = {kScale.r, kScale.g, kScale.b};
  const auto look = [](Type type, float thick, float said, bool shadows,
                       float translucency) {
    Stage stage;
    stage.lamp->setLightType(type);
    stage.lamp->setIntensity(type == Type::Directional ? 4.0f : 250.0f);
    stage.lamp->setRange(100.0f);
    stage.lamp->setCastShadows(shadows);
    stage.lamp->node()->transform().setPosition({0.0f, 0.0f, 8.0f});
    stage.lamp->node()->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    auto wax = flesh(1.0f);
    wax->setSubsurfaceTranslucency(translucency);
    wax->setSubsurfaceScatterAnisotropy(1.0f);
    wax->setGeometryThickness(said);
    stage.box({6.0f, 6.0f, thick}, 0.0f, wax);
    return stage.draw();
  };
  for (const Type type : {Type::Directional, Type::Point})
    for (const float thick : {0.15f, 0.4f}) {
      SCOPED_TRACE(testing::Message() << int(type) << ", " << thick);
      const PhImage without = look(type, thick, thick, false, 0.0f);
      if (!without.isValid())
        GTEST_SKIP() << "offscreen render unavailable";
      EXPECT_EQ(at(without, kSize / 2, kSize / 2)[0], 0);
      const PhImage said = look(type, thick, thick, false, 1.0f);
      // The shadow map knows better than what is said.
      const PhImage found = look(type, thick, 3.0f, true, 1.0f);
      const double falls =
          type == Type::Directional ? 4.0 : 250.0 / (8.0 * 8.0 + 1.0);
      for (int channel = 0; channel < 3; ++channel) {
        const double color = colors[channel];
        const double off = color - 0.8;
        const double length =
            kRadius * scales[channel] / (1.9 - color + 3.5 * off * off);
        const double by = thick / length;
        const double expected = falls * color / std::numbers::pi *
                                (std::exp(-by) + 3.0 * std::exp(-by / 3.0)) /
                                4.0;
        EXPECT_NEAR(linear(at(said, kSize / 2, kSize / 2)[channel]), expected,
                    0.005 + expected * 0.04);
        EXPECT_NEAR(linear(at(found, kSize / 2, kSize / 2)[channel]), expected,
                    0.005 + expected * 0.05);
      }
    }
}
