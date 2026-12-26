#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhTemporalAntialiasComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A picture laid over those before it, held against the same scene drawn many
// times as large and made smaller: that is what its edges should come to.
namespace {

constexpr int kSize = 128;
constexpr double kFrame = 1.0 / 60.0;

class PhTemporalAntialiasRender : public ::testing::Test {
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

bool PhTemporalAntialiasRender::_engineReady = false;

struct Stage {
  PhScene3d scene;
  std::shared_ptr<PhCameraComponent3d> camera;
  std::shared_ptr<PhTemporalAntialiasComponent3d> steady;
  int size;

  explicit Stage(bool steadied, int size = kSize) : size(size) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    scene.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    camera = std::make_shared<PhCameraComponent3d>();
    add("Camera")->addComponent(camera);
    camera->setResolution({size, size});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    if (steadied) {
      steady = std::make_shared<PhTemporalAntialiasComponent3d>();
      add("Steady")->addComponent(steady);
    }
  }
  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  PhNode3d *box(const PhVector3f &sides, const PhVector3f &at,
                const PhColor &color, float turned = 0.0f) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    auto *node = add("Box");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z()))));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterials({material});
    node->addComponent(renderer);
    node->transform().setPosition(at);
    node->transform().setRotation(
        PhQuaternionf(PhVector3f(0.0f, 0.0f, 1.0f), turned));
    return node;
  }
  // Wires thinner than a pixel, and a slab at a slant.
  void still() {
    for (int i = 0; i < 4; ++i)
      box({0.03f, 8.0f, 0.03f}, {float(i) * 1.1f - 2.6f, 0.0f, 8.0f},
          PhColor(1.0f, 1.0f, 1.0f, 1.0f), 0.13f * float(i + 1));
    box({1.6f, 1.6f, 0.1f}, {2.2f, 0.4f, 9.0f}, PhColor(0.9f, 0.4f, 0.1f, 1.0f),
        0.35f);
  }

  PhImage draw() {
    PhScene3dRenderer renderer;
    renderer.setSize(size, size);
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
  PhImage drawAt(double time) {
    scene.advanceContent(time);
    return draw();
  }
};

int difference(const PhImage &a, const PhImage &b) {
  if (!a.isValid() || !b.isValid() || a.width() != b.width() ||
      a.height() != b.height())
    return 256;
  int most = 0;
  for (size_t i = 0; i < static_cast<size_t>(a.width()) * a.height() * 4; ++i)
    most = std::max(most, std::abs(int(a.data()[i]) - int(b.data()[i])));
  return most;
}

float light(uint8_t signal) {
  const float s = float(signal) / 255.0f;
  return s <= 0.04045f ? s / 12.92f : std::pow((s + 0.055f) / 1.055f, 2.4f);
}
std::vector<float> lightOf(const PhImage &image, int times = 1) {
  const int size = image.width() / times;
  std::vector<float> all(size_t(size) * size * 3);
  for (int y = 0; y < size * times; ++y)
    for (int x = 0; x < size * times; ++x)
      for (int c = 0; c < 3; ++c)
        all[(size_t(y / times) * size + x / times) * 3 + c] +=
            light(image.data()[(size_t(y) * image.width() + x) * 4 + c]) /
            float(times * times);
  return all;
}
// The root of the mean square, in linear light.
float off(const std::vector<float> &a, const std::vector<float> &b) {
  double sum = 0.0;
  for (size_t i = 0; i < a.size(); ++i)
    sum += double(a[i] - b[i]) * (a[i] - b[i]);
  return float(std::sqrt(sum / double(a.size())));
}

} // namespace

// Nothing before it to be laid over: it is where it would be, and as sharp.
TEST_F(PhTemporalAntialiasRender, TheFirstPictureIsAsItWas) {
  Stage plain(false), steadied(true);
  plain.still();
  steadied.still();
  const PhImage expected = plain.drawAt(1.0);
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(expected, steadied.drawAt(1.0)), 1);
}

TEST_F(PhTemporalAntialiasRender, WhatStandsStillComesToWhatIsThere) {
  constexpr int kTimes = 8;
  Stage plain(false), steadied(true), large(false, kSize * kTimes);
  for (Stage *stage : {&plain, &steadied, &large})
    stage->still();
  const PhImage fine = large.drawAt(1.0);
  if (!fine.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto expected = lightOf(fine, kTimes);
  PhImage last, before;
  for (int step = 0; step < 48; ++step) {
    before = std::move(last);
    last = steadied.drawAt(1.0 + step * kFrame);
  }
  const float plainOff = off(lightOf(plain.drawAt(1.0)), expected);
  const float steadiedOff = off(lightOf(last), expected);
  RecordProperty("plain", std::to_string(plainOff));
  RecordProperty("steadied", std::to_string(steadiedOff));
  EXPECT_GT(plainOff, 0.02f);
  EXPECT_LT(steadiedOff, plainOff * 0.4f);
  // And hardly flickers.
  EXPECT_LT(off(lightOf(last), lightOf(before)), plainOff * 0.15f);
}

// Drawn again for the same moment, for another output, it is the same.
TEST_F(PhTemporalAntialiasRender, AMomentIsTheSameHoweverOftenItIsDrawn) {
  Stage once(true), often(true);
  once.still();
  often.still();
  PhImage first, again;
  for (int step = 0; step < 6; ++step) {
    first = once.drawAt(1.0 + step * kFrame);
    if (!first.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    often.drawAt(1.0 + step * kFrame);
    often.draw();
    again = often.draw();
  }
  EXPECT_LE(difference(first, again), 1);
}

// What goes past leaves nothing behind, and is as sharp as what stands still.
TEST_F(PhTemporalAntialiasRender, WhatMovesLeavesNoTrail) {
  Stage plain(false), steadied(true);
  PhNode3d *boxes[2];
  int i = 0;
  for (Stage *stage : {&plain, &steadied}) {
    stage->box({12.0f, 12.0f, 0.1f}, {0.0f, 0.0f, 12.0f},
               PhColor(0.1f, 0.2f, 0.5f, 1.0f));
    boxes[i++] =
        stage->box({0.8f, 1.2f, 0.4f}, {}, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  }
  PhImage expected, drawn;
  for (int step = 0; step < 24; ++step) {
    for (PhNode3d *box : boxes)
      box->transform().setPosition({float(step) * 0.13f - 2.0f, 0.1f, 8.0f});
    expected = plain.drawAt(1.0 + step * kFrame);
    drawn = steadied.drawAt(1.0 + step * kFrame);
  }
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int changed = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x) {
      // Within a pixel of an edge it may be either side's.
      bool isEdge = false;
      const uint8_t here = expected.data()[(size_t(y) * kSize + x) * 4];
      for (int v = std::max(y - 1, 0); v <= std::min(y + 1, kSize - 1); ++v)
        for (int u = std::max(x - 1, 0); u <= std::min(x + 1, kSize - 1); ++u)
          isEdge |= expected.data()[(size_t(v) * kSize + u) * 4] != here;
      changed +=
          !isEdge && std::abs(int(drawn.data()[(size_t(y) * kSize + x) * 4]) -
                              int(here)) > 3;
    }
  EXPECT_EQ(changed, 0);
}

// Nor of its colour: a floor of black and white has every grey between them
// round each edge, and no orange.
TEST_F(PhTemporalAntialiasRender, WhatMovesLeavesNoHue) {
  Stage steadied(true);
  for (int x = -6; x <= 6; ++x)
    for (int y = -6; y <= 6; ++y)
      steadied.box({0.8f, 0.8f, 0.1f}, {float(x) * 0.8f, float(y) * 0.8f, 9.0f},
                   (x + y) & 1 ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                               : PhColor(0.05f, 0.05f, 0.05f, 1.0f));
  PhNode3d *const box =
      steadied.box({1.5f, 5.0f, 0.2f}, {}, PhColor(1.0f, 0.4f, 0.05f, 1.0f));
  PhImage drawn;
  float past = 0.0f; // where its left side was three pictures ago, in pixels
  for (int step = 0; step < 24; ++step) {
    const float at = float(step) * 0.15f - 2.0f;
    box->transform().setPosition({at, 0.0f, 8.0f});
    drawn = steadied.drawAt(1.0 + step * kFrame);
    if (!drawn.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    past = kSize / 2.0f + (at - 3 * 0.15f - 0.75f) *
                              (kSize / 2.0f / std::tan(3.14159265f / 6.0f)) /
                              7.9f;
  }
  int most = 0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < int(past); ++x) {
      const uint8_t *pixel = drawn.data() + (size_t(y) * kSize + x) * 4;
      most = std::max(most, std::abs(int(pixel[0]) - int(pixel[2])));
    }
  EXPECT_LE(most, 6);
}

// Nor does what a moving camera goes past: two pixels from it, it is dark.
TEST_F(PhTemporalAntialiasRender, WhatIsPassedLeavesNoEcho) {
  Stage plain(false), steadied(true);
  for (Stage *stage : {&plain, &steadied})
    stage->box({0.8f, 3.0f, 0.4f}, {0.0f, 0.0f, 5.0f},
               PhColor(0.2f, 0.9f, 0.4f, 1.0f));
  const auto put = [](Stage &stage, int step) {
    stage.camera->node()->transform().setPosition(
        {float(step) * 0.05f - 0.6f, 0.0f, 0.0f});
    return stage.drawAt(1.0 + step * kFrame);
  };
  PhImage drawn;
  for (int step = 0; step < 24; ++step)
    drawn = put(steadied, step);
  const PhImage expected = put(plain, 23);
  if (!drawn.isValid() || !expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  int most = 0, looked = 0;
  for (int y = 2; y < kSize - 2; ++y)
    for (int x = 2; x < kSize - 2; ++x) {
      bool isDark = true;
      for (int v = -2; v <= 2; ++v)
        for (int u = -2; u <= 2; ++u)
          isDark =
              isDark &&
              expected.data()[(size_t(y + v) * kSize + x + u) * 4 + 1] == 0;
      if (!isDark)
        continue;
      ++looked;
      most = std::max(most, int(drawn.data()[(size_t(y) * kSize + x) * 4 + 1]));
    }
  EXPECT_GT(looked, 1000);
  EXPECT_LE(most, 2);
}

// Going past it all the time it is still nearer to what is there than one
// picture is.
TEST_F(PhTemporalAntialiasRender, AMovingCameraIsSteadiedToo) {
  constexpr int kTimes = 8;
  Stage plain(false), steadied(true), large(false, kSize * kTimes);
  for (Stage *stage : {&plain, &steadied, &large})
    stage->still();
  const auto put = [](Stage &stage, int step) {
    stage.camera->node()->transform().setPosition(
        {float(step) * 0.021f - 0.6f, float(step) * 0.008f, 0.0f});
    return stage.drawAt(1.0 + step * kFrame);
  };
  float plainOff = 0.0f, steadiedOff = 0.0f;
  for (int step = 0; step < 40; ++step) {
    const PhImage drawn = put(steadied, step);
    if (!drawn.isValid())
      GTEST_SKIP() << "offscreen render unavailable";
    if (step < 32)
      continue;
    const auto expected = lightOf(put(large, step), kTimes);
    plainOff += off(lightOf(put(plain, step)), expected);
    steadiedOff += off(lightOf(drawn), expected);
  }
  RecordProperty("plain", std::to_string(plainOff / 8));
  RecordProperty("steadied", std::to_string(steadiedOff / 8));
  EXPECT_LT(steadiedOff, plainOff * 0.8f);
}

// Another shot has nothing of the one before it, nor has going back in time.
TEST_F(PhTemporalAntialiasRender, ACutStartsAnew) {
  Stage plain(false), steadied(true);
  for (Stage *stage : {&plain, &steadied}) {
    stage->still();
    stage->box({3.0f, 1.0f, 0.2f}, {0.3f, 0.2f, -8.0f},
               PhColor(0.2f, 0.9f, 0.3f, 1.0f), 0.3f);
  }
  for (int step = 0; step < 10; ++step)
    steadied.drawAt(1.0 + step * kFrame);
  for (Stage *stage : {&plain, &steadied})
    stage->camera->node()->transform().setRotation(
        PhQuaternionf(PhVector3f(0.0f, 1.0f, 0.0f), 3.14159265f));
  const PhImage expected = plain.drawAt(1.0 + 10 * kFrame);
  if (!expected.isValid())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_LE(difference(expected, steadied.drawAt(1.0 + 10 * kFrame)), 1);
  for (int step = 11; step < 20; ++step)
    steadied.drawAt(1.0 + step * kFrame);
  EXPECT_LE(difference(plain.drawAt(1.05), steadied.drawAt(1.05)), 1);
}
