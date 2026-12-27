#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhBloomComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhMotionBlurComponent3d.hpp>
#include <scene/3d/components/PhTemporalAntialiasComponent3d.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <memory>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// What two eyes see: each thing where a person's eye at that place would have
// it on the screen, and each eye's picture where the layout says.
namespace {

constexpr int kWidth = 640;
constexpr int kHeight = 360;
constexpr float kFieldOfView = 50.0f;
constexpr float kApart = 0.1f;
constexpr float kMeet = 3.0f;

class PhStereoCameraRender : public ::testing::Test {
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

bool PhStereoCameraRender::_ready = false;

struct Stage {
  PhScene3d scene;
  PhNode3d *room = nullptr; // what everything is in
  PhNode3d *eye = nullptr;
  std::shared_ptr<PhCameraComponent3d> camera;

  Stage() {
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    room = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Room"));
    eye = add("Eye");
    camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    camera->setResolution({kWidth, kHeight});
    camera->setPerspective(kFieldOfView, 0.1f, 50.0f);
    camera->setAntiAliasing(PhCameraComponent3d::AntiAliasing::None);
    camera->setEyeDistance(kApart);
    camera->setConvergenceDistance(kMeet);
    scene.setRuntimeCamera(camera.get());
  }

  PhNode3d *add(const char *name) {
    return room->addChild(std::make_unique<PhNode3d>(name));
  }

  // Square on to a camera that is not turned.
  PhNode3d *card(const PhVector3f &at, float size, const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    material->setDoubleSided(true);
    auto *node = add("Card");
    node->transform().setPosition(at);
    node->transform().setRotation(PhQuaternionf(
        PhVector3f(1.0f, 0.0f, 0.0f), std::numbers::pi_v<float> / 2.0f));
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(size, size))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({material});
    node->addComponent(renderer);
    return node;
  }

  // Things of several colours at several distances, over a dark one.
  void furnish() {
    card({0.0f, 0.0f, 9.0f}, 20.0f, PhColor(0.1f, 0.15f, 0.2f, 1.0f));
    card({-0.35f, 0.2f, 1.5f}, 0.3f, PhColor(0.9f, 0.3f, 0.1f, 1.0f));
    card({0.5f, -0.3f, 3.0f}, 0.7f, PhColor(0.2f, 0.8f, 0.3f, 1.0f));
    card({0.8f, 0.9f, 6.0f}, 1.4f, PhColor(0.3f, 0.4f, 1.0f, 1.0f));
  }

  PhImage draw(PhStereoLayout layout, int width = kWidth,
               int height = kHeight) {
    camera->setStereoLayout(layout);
    PhScene3dRenderer renderer;
    renderer.setSize(width, height);
    renderer.setClearColor(scene.clearColor());
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene) || !renderer.image())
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

using Pixel = std::array<int, 4>;

Pixel at(const PhImage &image, int x, int y) {
  const uint8_t *bytes =
      image.data() + (static_cast<size_t>(y) * image.width() + x) * 4;
  return {bytes[0], bytes[1], bytes[2], bytes[3]};
}

// The furthest any channel is from what `expected` says of the pixel.
int furthest(const PhImage &image, int width, int height,
             const std::function<Pixel(int, int)> &expected) {
  if (!image.isValid() || image.width() != width || image.height() != height)
    return 256;
  int most = 0;
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) {
      const Pixel is = at(image, x, y);
      const Pixel should = expected(x, y);
      for (size_t c = 0; c < 4; ++c)
        most = std::max(most, std::abs(is[c] - should[c]));
    }
  return most;
}

int difference(const PhImage &a, const PhImage &b) {
  if (!b.isValid())
    return 256;
  return furthest(a, b.width(), b.height(),
                  [&](int x, int y) { return at(b, x, y); });
}

// The middle of what is lit, in pixels from the picture's left and top.
PhVector2f middleOf(const PhImage &image) {
  float x = 0.0f, y = 0.0f, all = 0.0f;
  for (int v = 0; v < image.height(); ++v)
    for (int u = 0; u < image.width(); ++u) {
      const auto lit = static_cast<float>(at(image, u, v)[0]);
      x += lit * (static_cast<float>(u) + 0.5f);
      y += lit * (static_cast<float>(v) + 0.5f);
      all += lit;
    }
  return all > 0.0f ? PhVector2f(x / all, y / all) : PhVector2f(-1.0f, -1.0f);
}

float focalPixels(int height) {
  return static_cast<float>(height) * 0.5f /
         std::tan(kFieldOfView * std::numbers::pi_v<float> / 360.0f);
}

} // namespace

// Through a screen that stands where the two meet: worked out here from the
// line between the eye and the thing.
TEST_F(PhStereoCameraRender, EachEyeHasThingsWhereAScreenWould) {
  for (const float meet : {kMeet, 0.0f})
    for (const float depth : {1.5f, 3.0f, 8.0f})
      for (const bool right : {false, true}) {
        SCOPED_TRACE(testing::Message() << "meet " << meet << ", depth "
                                        << depth << ", right " << right);
        Stage stage;
        stage.camera->setConvergenceDistance(meet);
        const float across = 0.1f * depth, up = -0.05f * depth;
        stage.card({across, up, depth}, 0.05f * depth,
                   PhColor(1.0f, 1.0f, 1.0f, 1.0f));
        // A card's edges are whole pixels, so its middle is only known to half
        // of one: a finer picture tells it.
        constexpr int kFiner = 4;
        const PhImage image = stage.draw(right ? PhStereoLayout::RightEye
                                               : PhStereoLayout::LeftEye,
                                         kFiner * kWidth, kFiner * kHeight);
        ASSERT_TRUE(image.isValid());
        const PhVector2f middle = middleOf(image) / float(kFiner);
        const float eye = right ? kApart / 2.0f : -kApart / 2.0f;
        // How far to the side it is seen, a metre ahead.
        float slope = (across - eye) / depth;
        if (meet > 0.0f)
          slope = (eye + (across - eye) * meet / depth) / meet;
        const float focal = focalPixels(kHeight);
        EXPECT_NEAR(middle.x(), kWidth / 2.0f + focal * slope, 0.3f);
        EXPECT_NEAR(middle.y(), kHeight / 2.0f - focal * up / depth, 0.3f);
        if (depth == kMeet && meet == kMeet)
          EXPECT_NEAR(middle.x(), kWidth / 2.0f + focal * across / depth, 0.3f);
      }
}

// To the side of the camera however it is turned, and metres whatever its
// scale.
TEST_F(PhStereoCameraRender, TheEyesGoWithTheCamera) {
  Stage stage;
  stage.furnish();
  const PhImage straight = stage.draw(PhStereoLayout::RightEye);
  ASSERT_TRUE(straight.isValid());
  stage.room->transform().setPosition({4.0f, -2.0f, 7.0f});
  stage.room->transform().setRotation(
      PhQuaternionf(PhVector3f(0.3f, 1.0f, 0.2f).normalized(), 1.1f));
  const PhImage turned = stage.draw(PhStereoLayout::RightEye);
  ASSERT_TRUE(turned.isValid());
  // A colour halfway between two steps may be rounded to either.
  int apart = 0;
  for (int y = 0; y < kHeight; ++y)
    for (int x = 0; x < kWidth; ++x) {
      const Pixel is = at(turned, x, y), was = at(straight, x, y);
      int most = 0;
      for (size_t c = 0; c < 4; ++c)
        most = std::max(most, std::abs(is[c] - was[c]));
      apart += most > 1;
    }
  // But for pixels an edge goes right through.
  EXPECT_LT(apart, 60);

  Stage scaled;
  scaled.eye->transform().setScale({5.0f, 5.0f, 5.0f});
  EXPECT_NEAR(scaled.camera->eye(true).position.x(), kApart / 2.0f, 1e-6f);
  EXPECT_NEAR(scaled.camera->eye(false).position.x(), -kApart / 2.0f, 1e-6f);
}

TEST_F(PhStereoCameraRender, EachEyeIsInItsPlace) {
  Stage stage;
  stage.furnish();
  const PhImage left = stage.draw(PhStereoLayout::LeftEye);
  const PhImage right = stage.draw(PhStereoLayout::RightEye);
  ASSERT_TRUE(left.isValid() && right.isValid());
  ASSERT_GT(difference(left, right), 100);
  ASSERT_GT(difference(left, stage.draw(PhStereoLayout::None)), 100);

  EXPECT_EQ(furthest(stage.draw(PhStereoLayout::Anaglyph), kWidth, kHeight,
                     [&](int x, int y) {
                       const Pixel other = at(right, x, y);
                       return Pixel{at(left, x, y)[0], other[1], other[2], 255};
                     }),
            0);
  EXPECT_EQ(furthest(stage.draw(PhStereoLayout::Checkerboard), kWidth, kHeight,
                     [&](int x, int y) {
                       return at((x + y) % 2 ? right : left, x, y);
                     }),
            0);

  // Halves of a picture twice as large are whole ones.
  const auto frame = [&](int width, int height) {
    stage.camera->setResolution({width, height});
  };
  frame(2 * kWidth, kHeight);
  EXPECT_EQ(furthest(stage.draw(PhStereoLayout::SideBySide, 2 * kWidth),
                     2 * kWidth, kHeight,
                     [&](int x, int y) {
                       return x < kWidth ? at(left, x, y)
                                         : at(right, x - kWidth, y);
                     }),
            0);
}

TEST_F(PhStereoCameraRender, SqueezedEachHalfHoldsAllOfIt) {
  Stage stage;
  stage.furnish();
  const PhImage left = stage.draw(PhStereoLayout::LeftEye);
  const PhImage right = stage.draw(PhStereoLayout::RightEye);
  stage.camera->setSqueezed(true);
  const auto mean = [](const Pixel &a, const Pixel &b) {
    Pixel out;
    for (size_t c = 0; c < 4; ++c)
      out[c] = (a[c] + b[c]) / 2;
    return out;
  };
  // To the half of a step that is rounded.
  EXPECT_LE(furthest(stage.draw(PhStereoLayout::SideBySide), kWidth, kHeight,
                     [&](int x, int y) {
                       const bool other = x >= kWidth / 2;
                       const int from = 2 * (other ? x - kWidth / 2 : x);
                       const PhImage &eye = other ? right : left;
                       return mean(at(eye, from, y), at(eye, from + 1, y));
                     }),
            1);
  EXPECT_LE(furthest(stage.draw(PhStereoLayout::OverUnder), kWidth, kHeight,
                     [&](int x, int y) {
                       const bool other = y >= kHeight / 2;
                       const int from = 2 * (other ? y - kHeight / 2 : y);
                       const PhImage &eye = other ? right : left;
                       return mean(at(eye, x, from), at(eye, x, from + 1));
                     }),
            1);
}

// A texture, as a layer or a movie takes it, holds the same.
TEST_F(PhStereoCameraRender, ATextureHoldsTheSame) {
  for (const auto layout :
       {PhStereoLayout::SideBySide, PhStereoLayout::RightEye}) {
    Stage stage;
    stage.furnish();
    const PhImage shown = stage.draw(layout);
    auto target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kWidth, kHeight);
    target->setClearColor(stage.scene.clearColor());
    target->enable();
    target->postProcessChain().setToneMapping(PhToneMapping::None);
    stage.camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    auto viewer = std::make_shared<PhCameraComponent3d>();
    stage.add("Viewer")->addComponent(viewer);
    stage.scene.setRuntimeCamera(viewer.get());
    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    ASSERT_TRUE(renderer.render(stage.scene));
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    auto commands = gpu->device()->acquireCommandBuffer();
    ASSERT_NE(target->colorTarget(), nullptr);
    PhImage image(kWidth, kHeight, PhPixelFormat::RGBA8);
    ASSERT_TRUE(target->colorTarget()->download(*commands, image.data()));
    EXPECT_EQ(difference(image, shown), 0);
    target->disable();
  }
}

// Neither the light nor the movement of one eye's picture is in the other's.
TEST_F(PhStereoCameraRender, EffectsStayInTheirEye) {
  for (const bool steady : {false, true}) {
    Stage stage;
    stage.furnish();
    auto blur = std::make_shared<PhMotionBlurComponent3d>();
    stage.add("Blur")->addComponent(blur);
    stage.add("Glow")->addComponent(std::make_shared<PhBloomComponent3d>());
    if (steady)
      stage.add("Steady")->addComponent(
          std::make_shared<PhTemporalAntialiasComponent3d>());
    // Twice, in turns, as the picture of both has them.
    double now = 1.0;
    const auto steps = [&](PhStereoLayout layout) {
      PhImage last;
      for (int i = 0; i < 6; ++i) {
        stage.scene.advanceContent(now += 1.0 / 60.0);
        last = stage.draw(layout);
      }
      now += 10.0; // forgotten
      return last;
    };
    const PhImage left = steps(PhStereoLayout::LeftEye);
    const PhImage right = steps(PhStereoLayout::RightEye);
    stage.camera->setResolution({2 * kWidth, kHeight});
    PhImage both;
    for (int i = 0; i < 6; ++i) {
      stage.scene.advanceContent(now += 1.0 / 60.0);
      both = stage.draw(PhStereoLayout::SideBySide, 2 * kWidth);
    }
    EXPECT_LE(furthest(both, 2 * kWidth, kHeight,
                       [&](int x, int y) {
                         return x < kWidth ? at(left, x, y)
                                           : at(right, x - kWidth, y);
                       }),
              steady ? 3 : 1)
        << steady;
  }
}

// Through a lens that bends, each thing is where the lens has it for that eye.
TEST_F(PhStereoCameraRender, ABentLensBendsWhatEachEyeSees) {
  PhCameraIntrinsics lens;
  lens.width = kWidth;
  lens.height = kHeight;
  lens.fx = lens.fy = 420.0f;
  lens.cx = 330.0f;
  lens.cy = 175.0f;
  lens.distortion = PhLensDistortion::BrownConrady;
  lens.coeffs = {-0.3f, 0.1f, 0.0f, 0.0f, 0.0f};
  for (const bool right : {false, true}) {
    Stage stage;
    stage.camera->setIntrinsics(lens);
    const PhVector3f place{0.9f, 0.5f, 2.0f};
    stage.card(place, 0.05f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    const PhImage image =
        stage.draw(right ? PhStereoLayout::RightEye : PhStereoLayout::LeftEye);
    ASSERT_TRUE(image.isValid());
    const float eye = right ? kApart / 2.0f : -kApart / 2.0f;
    const PhVector2f expected = lens.project(
        {place.x() - eye * (1.0f - place.z() / kMeet), -place.y(), place.z()});
    const PhVector2f middle = middleOf(image);
    EXPECT_NEAR(middle.x() - 0.5f, expected.x(), 0.4f);
    EXPECT_NEAR(middle.y() - 0.5f, expected.y(), 0.4f);
  }
}

// A finger on a thing in either half is on that thing.
TEST_F(PhStereoCameraRender, APointIsSeenAlongItsEyesLine) {
  for (const bool squeezed : {false, true})
    for (const auto layout :
         {PhStereoLayout::SideBySide, PhStereoLayout::OverUnder}) {
      Stage stage;
      stage.camera->setSqueezed(squeezed);
      const PhVector3f place{0.06f, 0.1f, 1.5f};
      stage.card(place, 0.08f, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      const PhImage image = stage.draw(layout);
      ASSERT_TRUE(image.isValid());
      const bool across = layout == PhStereoLayout::SideBySide;
      for (const bool right : {false, true}) {
        const int width = across ? kWidth / 2 : kWidth;
        const int height = across ? kHeight : kHeight / 2;
        const int fromX = right && across ? width : 0;
        const int fromY = right && !across ? height : 0;
        PhImage half(width, height, PhPixelFormat::RGBA8);
        for (int y = 0; y < height; ++y)
          std::memcpy(half.data() + static_cast<size_t>(y) * width * 4,
                      image.data() +
                          (static_cast<size_t>(y + fromY) * kWidth + fromX) * 4,
                      static_cast<size_t>(width) * 4);
        const PhVector2f middle = middleOf(half);
        ASSERT_GE(middle.x(), 0.0f);
        const auto ray = stage.camera->pictureToRay(
            {(middle.x() + static_cast<float>(fromX)) / kWidth,
             (middle.y() + static_cast<float>(fromY)) / kHeight},
            static_cast<float>(kWidth) / kHeight);
        ASSERT_TRUE(ray.has_value());
        const float along = (place.z() - ray->origin.z()) / ray->direction.z();
        EXPECT_NEAR(ray->origin.x() + along * ray->direction.x(), place.x(),
                    0.003f);
        EXPECT_NEAR(ray->origin.y() + along * ray->direction.y(), place.y(),
                    0.003f);
      }
    }
}
