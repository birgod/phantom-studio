#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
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
#include <scene/3d/components/PhVisibleRangeComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <numbers>
#include <random>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// What two eyes see all round: each thing where a person's eye would have it
// once the head is turned to it, whichever way that is.
namespace {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kDegree = kPi / 180.0f;
constexpr int kWidth = 1024;
constexpr int kHeight = 512;
constexpr float kApart = 0.2f;

class PhStereoPanoramaRender : public ::testing::Test {
protected:
  static bool _ready;
  static void SetUpTestSuite() { _ready = PhEngine::instance().initialize(); }
  static void TearDownTestSuite() {
    if (_ready)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_ready)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhStereoPanoramaRender::_ready = false;

// Which way one looks who has turned by `turn` and up by `rise`. The middle of
// an equirectangular picture is half a turn.
PhVector3f towards(float turn, float rise) {
  return {std::cos(rise) * std::sin(turn), std::sin(rise),
          std::cos(rise) * std::cos(turn)};
}

struct Stage {
  PhScene3d scene;
  PhNode3d *eye = nullptr;
  std::shared_ptr<PhPanoramicCameraComponent3d> camera;
  std::shared_ptr<PhMesh3dResource> ball = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeSphereGeometry(1.0f, 24, 16));

  Stage() {
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    eye = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Eye"));
    camera = std::make_shared<PhPanoramicCameraComponent3d>();
    camera->setFaceSize(512);
    camera->setNearPlane(0.05f);
    camera->setFarPlane(50.0f);
    camera->setEyeDistance(kApart);
    eye->addComponent(camera);
  }

  PhNode3d *add(const PhVector3f &at, float size, const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Ball"));
    node->transform().setPosition(at);
    node->transform().setScale({size, size, size});
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(ball));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({material});
    node->addComponent(renderer);
    return node;
  }

  // Balls of all colours all round.
  void furnish() {
    std::mt19937 random(7);
    std::uniform_real_distribution<float> any(0.0f, 1.0f);
    for (int i = 0; i < 160; ++i) {
      const float rise = std::asin(2.0f * any(random) - 1.0f);
      const float away = 1.2f + 4.0f * any(random);
      add(towards(2.0f * kPi * any(random), rise) * away,
          away * (0.04f + 0.1f * any(random)),
          PhColor(any(random), any(random), any(random), 1.0f));
    }
  }

  PhImage draw(PhStereoLayout layout, int width = kWidth,
               int height = kHeight) {
    camera->setStereoLayout(layout);
    PhScene3dRenderer renderer;
    renderer.setSize(width, height);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene, *camera) || !renderer.image())
      return {};
    return copy(*renderer.image());
  }

  static PhImage copy(const PhImage &drawn) {
    PhImage image(drawn.width(), drawn.height(), PhPixelFormat::RGBA8);
    std::memcpy(image.data(), drawn.data(),
                static_cast<size_t>(drawn.width()) * drawn.height() * 4);
    return image;
  }
};

const uint8_t *at(const PhImage &image, int x, int y) {
  return image.data() + (static_cast<size_t>(y) * image.width() + x) * 4;
}

int apart(const uint8_t *a, const uint8_t *b) {
  int most = 0;
  for (int c = 0; c < 4; ++c)
    most = std::max(most, std::abs(a[c] - b[c]));
  return most;
}

// The part of the picture, between two rows, where the two are not alike.
float share(const PhImage &a, const PhImage &b, int from = 0,
            int to = kHeight) {
  int unlike = 0;
  for (int y = from; y < to; ++y)
    for (int x = 0; x < a.width(); ++x)
      unlike += apart(at(a, x, y), at(b, x, y)) > 24 ? 1 : 0;
  return static_cast<float>(unlike) /
         static_cast<float>((to - from) * a.width());
}

// A quarter as large, for what is in it and not where its pixels fall.
PhImage smaller(const PhImage &image) {
  PhImage small(image.width() / 4, image.height() / 4, PhPixelFormat::RGBA8);
  for (int y = 0; y < small.height(); ++y)
    for (int x = 0; x < small.width(); ++x)
      for (int c = 0; c < 4; ++c) {
        int sum = 0;
        for (int i = 0; i < 16; ++i)
          sum += at(image, x * 4 + i % 4, y * 4 + i / 4)[c];
        small.data()[(static_cast<size_t>(y) * small.width() + x) * 4 + c] =
            static_cast<uint8_t>(sum / 16);
      }
  return small;
}

// The middle of what is lit, as a turn and a rise. `near` is about where, so
// that what goes over the picture's side is one thing.
PhVector2f middleOf(const PhImage &image, float near) {
  double turn = 0.0, rise = 0.0, all = 0.0;
  for (int y = 0; y < image.height(); ++y) {
    const double up = (0.5 - (y + 0.5) / image.height()) * kPi;
    for (int x = 0; x < image.width(); ++x) {
      const double lit = at(image, x, y)[0] * std::cos(up);
      // phEnvEquirectangularDirection's.
      const double way = 2.0 * kPi * ((x + 0.5) / image.width());
      turn += lit * std::remainder(way - near, 2.0 * kPi);
      rise += lit * up;
      all += lit;
    }
  }
  return all > 0.0 ? PhVector2f(static_cast<float>(near + turn / all),
                                static_cast<float>(rise / all))
                   : PhVector2f(99.0f, 99.0f);
}

} // namespace

TEST_F(PhStereoPanoramaRender, EachEyeSeesFromBesideWhicheverWayItLooks) {
  Stage stage;
  constexpr float kAway = 2.0f;
  constexpr float kPixel = 2.0f * kPi / kWidth;
  auto *ball =
      stage.add({0.0f, 0.0f, 0.0f}, 0.08f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  // In the middle of a view, between two, over the picture's side, and up and
  // down.
  for (const PhVector2f &way :
       {PhVector2f(0.0f, 0.0f), PhVector2f(22.5f, 0.0f),
        PhVector2f(90.0f, 0.0f), PhVector2f(180.0f, 0.0f),
        PhVector2f(205.0f, 35.0f), PhVector2f(290.0f, -35.0f)}) {
    const float turn = way.x() * kDegree;
    const float rise = way.y() * kDegree;
    ball->transform().setPosition(towards(turn, rise) * kAway);
    const float level = kAway * std::cos(rise);
    const float inwards = std::asin(0.5f * kApart / level);
    const float seenRise =
        std::atan2(kAway * std::sin(rise), level * std::cos(inwards));
    for (const bool right : {false, true}) {
      SCOPED_TRACE(std::to_string(way.x()) + ", " + std::to_string(way.y()) +
                   (right ? " right" : " left"));
      const PhImage image = stage.draw(right ? PhStereoLayout::RightEye
                                             : PhStereoLayout::LeftEye);
      ASSERT_TRUE(image.isValid());
      // To the other side of where the eye is.
      const float expected = turn + (right ? -inwards : inwards);
      const PhVector2f seen = middleOf(image, expected);
      EXPECT_NEAR(seen.x(), expected, 0.35f * kPixel);
      EXPECT_NEAR(seen.y(), seenRise, 0.35f * kPixel);
    }
  }
}

// The picture of an eye, where it looks some way, is that of one all-round
// camera that stands where the eye then is.
TEST_F(PhStereoPanoramaRender, IsWhatACameraWhereTheEyeIsWouldSee) {
  Stage stage;
  stage.furnish();
  stage.camera->setStereoViews(8);
  const PhImage eyes = stage.draw(PhStereoLayout::RightEye);
  ASSERT_TRUE(eyes.isValid());
  constexpr int kTop = kHeight * 47 / 180;
  constexpr int kBottom = kHeight - kTop;
  int unlike = 0, unlikeFromMiddle = 0, all = 0;
  const PhImage middle = stage.draw(PhStereoLayout::None);
  for (int column = 37; column < kWidth; column += 90) {
    const float turn = 2.0f * kPi * (static_cast<float>(column) + 0.5f) /
                       static_cast<float>(kWidth);
    const PhVector3f beside(std::cos(turn), 0.0f, -std::sin(turn));
    stage.eye->transform().setPosition(beside * (0.5f * kApart));
    const PhImage there = stage.draw(PhStereoLayout::None);
    ASSERT_TRUE(there.isValid());
    for (int y = kTop; y < kBottom; ++y) {
      ++all;
      const uint8_t *seen = at(eyes, column, y);
      unlike += apart(seen, at(there, column, y)) > 24 ? 1 : 0;
      unlikeFromMiddle += apart(seen, at(middle, column, y)) > 24 ? 1 : 0;
    }
  }
  EXPECT_LT(unlike, all / 40);
  EXPECT_GT(unlikeFromMiddle, 5 * unlike);
}

// Above, where no one camera is right, few views and many come to the same.
TEST_F(PhStereoPanoramaRender, FewViewsSeeWhatManyDo) {
  Stage stage;
  stage.furnish();
  stage.camera->setFaceSize(1024);
  stage.camera->setEyeDistance(0.064f);
  stage.camera->setStereoViews(32);
  const PhImage drawn = stage.draw(PhStereoLayout::LeftEye);
  const PhImage other = stage.draw(PhStereoLayout::RightEye);
  ASSERT_TRUE(drawn.isValid() && other.isValid());
  const PhImage many = smaller(drawn);
  const int rows = many.height();
  EXPECT_GT(share(smaller(other), many, 0, rows), 0.08f);
  for (const int views : {4, 8, 16}) {
    SCOPED_TRACE(views);
    stage.camera->setStereoViews(views);
    const PhImage few = stage.draw(PhStereoLayout::LeftEye);
    ASSERT_TRUE(few.isValid());
    const float unlike = share(smaller(few), many, 0, rows);
    EXPECT_LT(unlike, 0.005f);
  }
}

// It is laid out anew each time, and comes to the same.
TEST_F(PhStereoPanoramaRender, IsTheSamePictureEachTime) {
  Stage stage;
  stage.furnish();
  const PhImage first = stage.draw(PhStereoLayout::Anaglyph);
  ASSERT_TRUE(first.isValid());
  stage.camera->setStereoViews(12);
  stage.draw(PhStereoLayout::Anaglyph);
  stage.camera->setStereoViews(8);
  const PhImage again = stage.draw(PhStereoLayout::Anaglyph);
  ASSERT_TRUE(again.isValid());
  EXPECT_EQ(std::memcmp(first.data(), again.data(),
                        static_cast<size_t>(kWidth) * kHeight * 4),
            0);
}

TEST_F(PhStereoPanoramaRender, TheEyesAreOneStraightUpAndDown) {
  Stage stage;
  stage.furnish();
  const PhImage left = stage.draw(PhStereoLayout::LeftEye);
  const PhImage right = stage.draw(PhStereoLayout::RightEye);
  const PhImage middle = stage.draw(PhStereoLayout::None);
  ASSERT_TRUE(left.isValid() && right.isValid() && middle.isValid());
  constexpr int kCap = kHeight * 9 / 180;
  EXPECT_LT(share(left, right, 0, kCap), 0.002f);
  EXPECT_LT(share(left, middle, 0, kCap), 0.02f);
  EXPECT_LT(share(left, right, kHeight - kCap, kHeight), 0.002f);
  // Not so round the horizon.
  EXPECT_GT(share(left, right, kHeight / 3, 2 * kHeight / 3), 0.1f);
}

TEST_F(PhStereoPanoramaRender, EyesInOnePlaceSeeWhatOneDoes) {
  Stage stage;
  stage.furnish();
  stage.camera->setEyeDistance(0.0f);
  const PhImage one = stage.draw(PhStereoLayout::None);
  const PhImage eye = stage.draw(PhStereoLayout::LeftEye);
  ASSERT_TRUE(one.isValid() && eye.isValid());
  EXPECT_LT(share(one, eye), 0.012f);
}

// Where a dome's screen is, both see a thing in one place, whichever way and
// however high.
TEST_F(PhStereoPanoramaRender, WhatIsAsFarAsTheScreenIsOnIt) {
  Stage stage;
  constexpr float kScreen = 2.0f;
  stage.camera->setLayout(PhEnvironmentLayout::Domemaster);
  for (const float rise : {15.0f, 40.0f, 60.0f, 72.0f, 88.0f})
    stage.add(towards(rise * 0.1f, rise * kDegree) * kScreen, 0.05f,
              PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const auto unlike = [&] {
    const PhImage left = stage.draw(PhStereoLayout::LeftEye, 512, 512);
    const PhImage right = stage.draw(PhStereoLayout::RightEye, 512, 512);
    return left.isValid() && right.isValid() ? share(left, right, 0, 512)
                                             : 1.0f;
  };
  stage.camera->setConvergenceDistance(0.0f);
  const float straight = unlike();
  stage.camera->setConvergenceDistance(kScreen);
  const float meeting = unlike();
  EXPECT_LT(meeting, 0.25f * straight);
  EXPECT_GT(straight, 0.001f);
}

TEST_F(PhStereoPanoramaRender, EachEyeIsWhereTheLayoutSays) {
  Stage stage;
  stage.furnish();
  constexpr int kW = 256;
  constexpr int kH = 128;
  const PhImage left = stage.draw(PhStereoLayout::LeftEye, kW, kH);
  const PhImage right = stage.draw(PhStereoLayout::RightEye, kW, kH);
  ASSERT_TRUE(left.isValid() && right.isValid());
  const PhImage over = stage.draw(PhStereoLayout::OverUnder, kW, 2 * kH);
  const PhImage beside = stage.draw(PhStereoLayout::SideBySide, 2 * kW, kH);
  ASSERT_TRUE(over.isValid() && beside.isValid());
  int most = 0;
  for (int y = 0; y < kH; ++y)
    for (int x = 0; x < kW; ++x) {
      most = std::max(most, apart(at(over, x, y), at(left, x, y)));
      most = std::max(most, apart(at(over, x, y + kH), at(right, x, y)));
      most = std::max(most, apart(at(beside, x, y), at(left, x, y)));
      most = std::max(most, apart(at(beside, x + kW, y), at(right, x, y)));
    }
  EXPECT_EQ(most, 0);
}

// All of the views go by the distance from between the eyes, or a thing would
// be there in some and not in others.
TEST_F(PhStereoPanoramaRender, WhatShowsAtADistanceDoesSoToBothEyes) {
  Stage stage;
  // Between two views, one of which is from nearer and one from further.
  auto *ball = stage.add(towards(22.5f * kDegree, 0.0f) * 2.0f, 0.2f,
                         PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const PhImage always = stage.draw(PhStereoLayout::Anaglyph);
  auto range = std::make_shared<PhVisibleRangeComponent3d>();
  range->setTo(2.001f);
  ball->addComponent(range);
  const PhImage near = stage.draw(PhStereoLayout::Anaglyph);
  range->setTo(1.999f);
  const PhImage far = stage.draw(PhStereoLayout::Anaglyph);
  ASSERT_TRUE(always.isValid() && near.isValid() && far.isValid());
  EXPECT_FLOAT_EQ(share(near, always), 0.0f);
  EXPECT_FLOAT_EQ(middleOf(far, 0.0f).x(), 99.0f);
}

TEST_F(PhStereoPanoramaRender, FillsItsTargetTextureToo) {
  Stage stage;
  stage.furnish();
  const auto target = std::make_shared<PhRenderTextureResource>();
  target->setSize(256, 256);
  target->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  target->postProcessChain().setToneMapping(PhToneMapping::None);
  target->postProcessChain().setFxaaEnabled(false);
  stage.camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
  auto *node =
      stage.scene.rootNode()->addChild(std::make_unique<PhNode3d>("View"));
  auto view = std::make_shared<PhCameraComponent3d>();
  node->addComponent(view);
  stage.scene.setRuntimeCamera(view.get());
  stage.camera->setStereoLayout(PhStereoLayout::OverUnder);
  stage.scene.load();
  const auto taken = [&] {
    PhScene3dRenderer renderer;
    renderer.setSize(32, 32);
    return renderer.render(stage.scene) ? target->acquireImage() : nullptr;
  };
  const auto both = taken();
  ASSERT_NE(both, nullptr);
  const PhImage expected = stage.draw(PhStereoLayout::OverUnder, 256, 256);
  ASSERT_TRUE(expected.isValid());
  EXPECT_LT(share(*both, expected, 0, 256), 0.002f);

  // And one eye again after that.
  stage.camera->setStereoLayout(PhStereoLayout::None);
  const auto one = taken();
  ASSERT_NE(one, nullptr);
  EXPECT_GT(share(*one, expected, 0, 256), 0.05f);
}

TEST(PhStereoPanoramaSettings, KeepWithinWhatTheyMayBe) {
  PhPanoramicCameraComponent3d camera;
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 2.0f);
  camera.setStereoLayout(PhStereoLayout::OverUnder);
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 1.0f);
  camera.setSqueezed(true);
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 2.0f);
  camera.setSqueezed(false);
  camera.setStereoLayout(PhStereoLayout::SideBySide);
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 4.0f);
  camera.setStereoLayout(PhStereoLayout::LeftEye);
  EXPECT_FLOAT_EQ(camera.aspectRatio(), 2.0f);
  for (const auto &[given, kept] :
       {std::pair{0, 4}, {4, 4}, {5, 8}, {12, 12}, {30, 32}, {99, 32}}) {
    camera.setStereoViews(given);
    EXPECT_EQ(camera.stereoViews(), kept);
  }
  camera.setEyeDistance(-1.0f);
  EXPECT_FLOAT_EQ(camera.eyeDistance(), 0.0f);
}
