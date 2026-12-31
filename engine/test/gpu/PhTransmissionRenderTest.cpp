#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <tuple>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What is seen through glass, held against the same picture without it, and
// against rays bent here.
namespace {

constexpr int kSize = 192;
constexpr float kEye = -5.0f; // on z, looking along it
const float kTan = std::tan(30.0f * std::numbers::pi_v<float> / 180.0f);

using AntiAliasing = PhCameraComponent3d::AntiAliasing;

class PhTransmissionRender : public ::testing::Test {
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

bool PhTransmissionRender::_engineReady = false;

const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f, 1.0f);

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;

  explicit Stage(float clearAlpha = 1.0f) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, clearAlpha));
    camera = std::make_shared<PhCameraComponent3d>();
    auto *eye = add("Camera");
    eye->addComponent(camera);
    eye->transform().setPosition({0.0f, 0.0f, kEye});
    eye->transform().lookAt(PhVector3f(0.0f, 0.0f, 0.0f));
    camera->setResolution({kSize, kSize});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    camera->setAntiAliasing(AntiAliasing::None);
    scene.setRuntimeCamera(camera.get());
    // Without any lamp a scene is given one.
    auto lamp = std::make_shared<PhLightComponent3d>();
    lamp->setIntensity(0.0f);
    add("Lamp")->addComponent(lamp);
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  static PhRef<PhMesh3dResource> boxOf(const PhVector3f &sides) {
    return PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z())));
  }
  PhNode3d *box(const PhVector3f &sides, const PhVector3f &at,
                std::shared_ptr<PhMaterial3dResource> material) {
    auto *node = add("Box");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(boxOf(sides));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(renderer);
    node->transform().setPosition(at);
    return node;
  }
  PhNode3d *glowing(const PhVector3f &sides, const PhVector3f &at,
                    const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    material->setTransparent(color.a < 1.0f);
    return box(sides, at, material);
  }
  // Red on the left and blue on the right, their front at `z`.
  void wall(float z) {
    glowing({40.0f, 40.0f, 1.0f}, {-20.0f, 0.0f, z + 0.5f}, kRed);
    glowing({40.0f, 40.0f, 1.0f}, {20.0f, 0.0f, z + 0.5f}, kBlue);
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

// Clear and colourless, and no more than that.
std::shared_ptr<PhPbrMaterial3dResource> glass(float ior, float thickness) {
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  material->setSpecularRoughness(0.0f);
  material->setSpecularIor(ior);
  material->setTransmissionWeight(1.0f);
  material->setGeometryThickness(thickness);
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

// The way a pixel in the middle row is seen, for a metre along the view.
float slopeAt(int x) { return ((x + 0.5f) / kSize * 2.0f - 1.0f) * kTan; }

} // namespace

// What bends light no more than air is not there.
TEST_F(PhTransmissionRender, WhatBendsNothingIsNotSeen) {
  struct Case {
    const char *name;
    AntiAliasing samples = AntiAliasing::None;
    float fog = 0.0f;
    bool flat = false;
    bool copies = false;
  };
  for (const Case &each :
       {Case{"plain"}, Case{"multisampled", AntiAliasing::MSAA4x},
        Case{"in fog", AntiAliasing::None, 0.15f},
        Case{"in fog, multisampled", AntiAliasing::MSAA4x, 0.15f},
        Case{"orthographic", AntiAliasing::None, 0.0f, true},
        Case{"copies", AntiAliasing::None, 0.0f, false, true}}) {
    SCOPED_TRACE(each.name);
    PhImage drawn[2];
    for (int with = 0; with < 2; ++with) {
      Stage stage;
      stage.camera->setAntiAliasing(each.samples);
      if (each.flat)
        stage.camera->setOrthographic(-3.0f, 3.0f, -3.0f, 3.0f, 0.1f, 100.0f);
      if (each.fog > 0.0f) {
        auto fog = std::make_shared<PhFogComponent3d>();
        fog->setDensity(each.fog);
        fog->setColor(PhColor(0.3f, 0.8f, 0.5f, 1.0f));
        stage.add("Fog")->addComponent(fog);
      }
      stage.wall(3.0f);
      stage.glowing({0.5f, 0.5f, 0.5f}, {0.6f, 0.3f, 1.5f},
                    PhColor(1.0f, 0.9f, 0.2f, 1.0f));
      if (with && each.copies) {
        auto copies = std::make_shared<PhMeshCopiesComponent3d>();
        copies->setMesh(Stage::boxOf({1.0f, 1.0f, 0.1f}));
        copies->setMaterials({glass(1.0f, 0.5f)});
        // In the middle, so that none of its sides is seen.
        copies->change(&PhMeshCopySettings::gridCount, PhVector3i(1, 1, 1),
                       "gridCount");
        stage.add("Copies")->addComponent(copies);
      } else if (with) {
        stage.box({2.0f, 2.0f, 0.1f}, {0.0f, 0.0f, 0.0f}, glass(1.0f, 0.5f));
      }
      drawn[with] = stage.draw();
    }
    if (!drawn[0].isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    // Schlick's mirror is there at a grazing angle whatever the index is.
    EXPECT_LE(difference(drawn[0], drawn[1]), 3);
  }
}

// By Snell's law: where the edge between two colours is seen through a pane
// that stands at an angle.
TEST_F(PhTransmissionRender, LightIsBentAsSnellSays) {
  constexpr float kWall = 2.0f, kThick = 0.8f, kIor = 1.5f;
  constexpr double kTurned = 40.0 * std::numbers::pi / 180.0;
  Stage stage;
  stage.wall(kWall);
  auto *pane =
      stage.box({2.4f, 2.4f, 0.02f}, {0.0f, 0.0f, 0.0f}, glass(kIor, kThick));
  pane->transform().setRotation(
      PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), static_cast<float>(kTurned)));
  const PhImage drawn = stage.draw();
  if (!drawn.isValid())
    GTEST_SKIP() << "offscreen render unavailable";

  // In the plane y = 0, by x and z. The pane's front, and which way it faces.
  const Eigen::Vector3f back =
      pane->worldMatrix().toEigen().block<3, 1>(0, 2).normalized();
  const Eigen::Vector2d facing(-back.x(), -back.z());
  const Eigen::Vector2d eye(0.0, kEye);
  int looked = 0, wrong = 0, moved = 0;
  for (int x = 0; x < kSize; ++x) {
    const Eigen::Vector2d way = Eigen::Vector2d(slopeAt(x), 1.0).normalized();
    const double distance = (facing * 0.01 - eye).dot(facing) / way.dot(facing);
    const Eigen::Vector2d hit = eye + way * distance;
    // Well inside its sides.
    if ((hit - facing * 0.01).norm() > 1.1)
      continue;
    const Eigen::Vector2d along = way - facing * way.dot(facing);
    const double sine = along.norm() / kIor;
    const Eigen::Vector2d inside =
        along.normalized() * sine - facing * std::sqrt(1.0 - sine * sine);
    const Eigen::Vector2d out = hit + inside * kThick;
    // The eye is on the edge's plane, so what is right of that is blue.
    const uint8_t *pixel = at(drawn, x, kSize / 2);
    const bool isBlue = pixel[2] > pixel[0];
    ++looked;
    wrong += isBlue != (out.x() > 0.0);
    moved += isBlue != (slopeAt(x) > 0.0f);
  }
  EXPECT_GT(looked, 40);
  EXPECT_LE(wrong, 1);
  EXPECT_GE(moved, 5) << "nothing was bent";
}

// Frosted glass: the further what is behind it, the less sharp, and by as much
// as the light goes apart on the way.
TEST_F(PhTransmissionRender, RoughGlassBlursWhatIsFar) {
  constexpr float kRough = 0.5f, kIor = 1.5f;
  double widths[3]{};
  const float gaps[] = {0.02f, 0.6f, 3.0f};
  for (int i = 0; i < 3; ++i) {
    Stage stage;
    stage.wall(gaps[i]);
    auto frosted = glass(kIor, 0.0f);
    frosted->setSpecularRoughness(kRough);
    stage.box({5.0f, 5.0f, 0.02f}, {0.0f, 0.0f, -0.01f}, frosted);
    const PhImage drawn = stage.draw();
    if (!drawn.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    // How wide the step from one colour to the other is: the deviation of its
    // slope.
    double sum = 0.0, mean = 0.0, square = 0.0;
    const auto blue = [&](int x) {
      const uint8_t *pixel = at(drawn, x, kSize / 2);
      const double b = linear(pixel[2]), r = linear(pixel[0]);
      return b / (b + r);
    };
    for (int x = 30; x < kSize - 30; ++x) {
      const double step = blue(x + 1) - blue(x), place = x + 0.5;
      sum += step;
      mean += step * place;
      square += step * place * place;
    }
    mean /= sum;
    widths[i] = std::sqrt(std::max(square / sum - mean * mean, 0.0));
  }
  const auto expected = [&](float gap) {
    const double spread = kRough * kRough * (kIor - 1.0);
    return spread * gap * 0.5 * kSize / kTan / (gap - kEye);
  };
  EXPECT_LT(widths[0], 0.8) << "what touches it is not sharp";
  EXPECT_NEAR(widths[1], expected(gaps[1]), 0.25 * expected(gaps[1]) + 0.3);
  EXPECT_NEAR(widths[2], expected(gaps[2]), 0.25 * expected(gaps[2]) + 0.3);
}

// What is twice as thick leaves the square of what is left.
TEST_F(PhTransmissionRender, ThickerGlassIsDarker) {
  const PhColor tint(0.5f, 0.8f, 1.0f, 1.0f);
  for (const auto &[depth, thickness, power] :
       {std::tuple{0.1f, 0.2f, 2.0}, std::tuple{0.1f, 0.1f, 1.0},
        std::tuple{0.0f, 0.7f, 1.0}}) {
    Stage stage;
    stage.glowing({40.0f, 40.0f, 1.0f}, {0.0f, 0.0f, 3.5f},
                  PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto colored = glass(1.0f, thickness);
    colored->setTransmissionColor(tint);
    colored->setTransmissionDepth(depth);
    stage.box({2.0f, 2.0f, 0.1f}, {0.0f, 0.0f, 0.0f}, colored);
    const PhImage drawn = stage.draw();
    if (!drawn.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    const uint8_t *pixel = at(drawn, kSize / 2, kSize / 2);
    EXPECT_NEAR(linear(pixel[0]), std::pow(tint.r, power), 0.02);
    EXPECT_NEAR(linear(pixel[1]), std::pow(tint.g, power), 0.02);
    EXPECT_NEAR(linear(pixel[2]), 1.0, 0.02);
  }
}

// The picture has what stands before the glass as well, and it is not to be
// found in it.
TEST_F(PhTransmissionRender, WhatIsBeforeItIsNotSeenInIt) {
  PhImage drawn[2];
  for (int with = 0; with < 2; ++with) {
    Stage stage;
    stage.wall(3.0f);
    stage.glowing({0.3f, 0.6f, 0.2f}, {0.0f, 0.0f, -1.5f},
                  PhColor(0.0f, 1.0f, 0.0f, 1.0f));
    if (with)
      stage.box({3.0f, 3.0f, 0.02f}, {0.0f, 0.0f, 0.0f}, glass(1.5f, 1.0f))
          ->transform()
          .setRotation(
              PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f),
                            40.0f * std::numbers::pi_v<float> / 180.0f));
    drawn[with] = stage.draw();
  }
  if (!drawn[0].isValid() || !drawn[1].isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int green = 0, more = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      const bool was = at(drawn[0], x, y)[1] > 40;
      green += was;
      more += !was && at(drawn[1], x, y)[1] > 40;
    }
  EXPECT_GT(green, 100);
  EXPECT_EQ(more, 0);
  EXPECT_GT(difference(drawn[0], drawn[1]), 100) << "nothing was bent";
}

// Whatever else is seen through and stands before it is drawn over it,
// wherever in the tree the two are.
TEST_F(PhTransmissionRender, WhatIsSeenThroughBeforeItStays) {
  PhImage drawn[2];
  for (int with = 0; with < 2; ++with) {
    Stage stage;
    stage.wall(3.0f);
    stage.glowing({0.8f, 0.8f, 0.05f}, {0.0f, 0.0f, -1.0f},
                  PhColor(0.0f, 1.0f, 0.0f, 0.5f));
    if (with)
      stage.box({2.0f, 2.0f, 0.1f}, {0.0f, 0.0f, 0.0f}, glass(1.0f, 0.5f));
    drawn[with] = stage.draw();
  }
  if (!drawn[0].isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(at(drawn[0], kSize / 2 + 4, kSize / 2)[1], 100);
  EXPECT_LE(difference(drawn[0], drawn[1]), 3);
}

// A picture with nothing in it stays open where glass is.
TEST_F(PhTransmissionRender, NothingBehindStaysOpen) {
  Stage stage(0.0f);
  stage.glowing({1.0f, 1.0f, 0.2f}, {-0.6f, 0.0f, 2.0f}, kRed);
  stage.box({2.0f, 2.0f, 0.1f}, {0.0f, 0.0f, 0.0f}, glass(1.5f, 0.0f));
  const PhImage drawn = stage.draw();
  if (!drawn.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const int middle = kSize / 2;
  EXPECT_EQ(at(drawn, 4, middle)[3], 0);
  EXPECT_LT(at(drawn, middle + 24, middle)[3], 16);
  EXPECT_EQ(at(drawn, middle - 14, middle)[3], 255);
  EXPECT_GT(at(drawn, middle - 14, middle)[0], 240);
}

TEST_F(PhTransmissionRender, WeightMetalAndOpacitySayHowMuch) {
  const auto middleOf = [](const auto &change) {
    Stage stage;
    stage.glowing({40.0f, 40.0f, 1.0f}, {0.0f, 0.0f, 3.5f},
                  PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto material = glass(1.0f, 0.1f);
    change(*material);
    stage.box({2.0f, 2.0f, 0.1f}, {0.0f, 0.0f, 0.0f}, material);
    const PhImage drawn = stage.draw();
    return drawn.isValid() ? linear(at(drawn, kSize / 2, kSize / 2)[0]) : -1.0;
  };
  const double all = middleOf([](auto &) {});
  if (all < 0.0)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_NEAR(all, 1.0, 0.02);
  // Nothing lights it, so what does not come from behind is black.
  EXPECT_NEAR(middleOf([](auto &m) { m.setTransmissionWeight(0.5f); }), 0.5,
              0.02);
  EXPECT_NEAR(middleOf([](auto &m) { m.setBaseMetalness(1.0f); }), 0.0, 0.02);
  EXPECT_NEAR(middleOf([](auto &m) { m.setTransmissionWeight(0.0f); }), 0.0,
              0.02);
  const auto black = [](float opacity, bool transparent) {
    return [=](auto &m) {
      m.setTransmissionColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
      m.setBaseColor(PhColor(1.0f, 1.0f, 1.0f, opacity));
      m.setTransparent(transparent);
    };
  };
  EXPECT_NEAR(middleOf(black(0.25f, true)), 0.75, 0.02);
  EXPECT_NEAR(middleOf(black(0.25f, false)), 0.0, 0.02);
}

// Each colour by an index of its own, which is what the Abbe number says of the
// three lines it is measured by.
TEST_F(PhTransmissionRender, ColoursGoApartByTheAbbeNumber) {
  constexpr float kWall = 2.0f, kThick = 1.2f, kIor = 1.6f;
  constexpr double kTurned = 50.0 * std::numbers::pi / 180.0;
  const auto look = [&](float scale, float abbe) {
    Stage stage;
    stage.glowing({40.0f, 40.0f, 1.0f}, {20.0f, 0.0f, kWall + 0.5f},
                  PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    stage.glowing({40.0f, 40.0f, 1.0f}, {-20.0f, 0.0f, kWall + 0.5f},
                  PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto material = glass(kIor, kThick);
    material->setTransmissionDispersionScale(scale);
    material->setTransmissionDispersionAbbeNumber(abbe);
    stage.box({3.0f, 3.0f, 0.02f}, {0.0f, 0.0f, 0.0f}, material)
        ->transform()
        .setRotation(PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f),
                                   static_cast<float>(kTurned)));
    return stage.draw();
  };
  // Where the edge is in the middle row, by the colour.
  const auto edge = [](const PhImage &image, int channel) {
    int x = 40;
    while (x < kSize - 40 && at(image, x, kSize / 2)[channel] < 128)
      ++x;
    return x;
  };
  const PhImage together = look(0.0f, 4.0f);
  if (!together.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_EQ(edge(together, 0), edge(together, 1));
  EXPECT_EQ(edge(together, 2), edge(together, 1));
  const PhImage apart = look(1.0f, 4.0f);
  EXPECT_EQ(difference(apart, look(0.5f, 2.0f)), 0);

  const auto inverseSquare = [](double metres) {
    return 1.0 / (metres * metres);
  };
  const double red = inverseSquare(0.6563), yellow = inverseSquare(0.5876),
               blue = inverseSquare(0.4861);
  const double lines[] = {red, yellow, blue};
  int edges[3];
  for (int channel = 0; channel < 3; ++channel) {
    const double ior =
        kIor + (kIor - 1.0) / 4.0 * (lines[channel] - yellow) / (blue - red);
    // As LightIsBentAsSnellSays has it.
    const Eigen::Vector2d facing(-std::sin(kTurned), -std::cos(kTurned));
    const Eigen::Vector2d eye(0.0, kEye);
    int expected = 40;
    for (; expected < kSize - 40; ++expected) {
      const Eigen::Vector2d way =
          Eigen::Vector2d(slopeAt(expected), 1.0).normalized();
      const Eigen::Vector2d hit =
          eye + way * ((facing * 0.01 - eye).dot(facing) / way.dot(facing));
      const Eigen::Vector2d along = way - facing * way.dot(facing);
      const double sine = along.norm() / ior;
      const Eigen::Vector2d inside =
          along.normalized() * sine - facing * std::sqrt(1.0 - sine * sine);
      if ((hit + inside * kThick).x() > 0.0)
        break;
    }
    edges[channel] = edge(apart, channel);
    EXPECT_NEAR(edges[channel], expected, 1) << channel;
  }
  EXPECT_GE(std::abs(edges[2] - edges[0]), 2) << "they went apart";
}

// A pane moves nothing and has its colour whatever its depth is said to be.
TEST_F(PhTransmissionRender, AThinPaneBendsNothing) {
  const auto look = [](bool thin, float thickness, float depth) {
    Stage stage;
    stage.wall(3.0f);
    auto material = glass(1.0f, thickness);
    material->setSpecularIor(thin ? 1.5f : 1.0f);
    material->setSpecularWeight(0.0f);
    material->setTransmissionColor(PhColor(0.5f, 0.7f, 0.9f, 1.0f));
    material->setTransmissionDepth(depth);
    material->setGeometryThinWalled(thin);
    stage.box({2.0f, 2.0f, 0.02f}, {0.6f, 0.0f, 0.0f}, material)
        ->transform()
        .setRotation(PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), 0.6f));
    return stage.draw();
  };
  const PhImage plain = look(false, 0.0f, 0.0f);
  if (!plain.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(plain, look(true, 0.8f, 0.3f)), 1);
}
