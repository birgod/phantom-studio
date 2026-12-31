#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhTexturePool.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include "PhCanvasPixels.hpp"
#include "PhTexturePoolTesting.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// What a layer drawn as one with all in it comes to can only be told from the
// pixels: rects of one colour on a small canvas, read where they do and do not
// lie over one another.
namespace {

constexpr int kSize = 64;
constexpr float kNear = 1.6f / 255.0f;
using Blend = PhGroupLayerComponent::BlendMode;
using Matte = PhGroupLayerComponent::MatteMode;

float halfToFloat(uint16_t half) {
  const int exponent = (half >> 10) & 0x1f;
  const auto mantissa = static_cast<float>(half & 0x3ff);
  const float value = exponent == 0
                          ? std::ldexp(mantissa, -24)
                          : std::ldexp(mantissa + 1024.0f, exponent - 25);
  return half & 0x8000 ? -value : value;
}

class PhGroupLayerRender : public ::testing::Test {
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
    canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvas->setSize({kSize, kSize});
    shown = add<PhCanvasLayerComponent>(*canvas);
    shown->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  }

  template <typename Component> static Component *add(PhLayer &layer) {
    auto made = std::make_shared<Component>();
    auto *raw = made.get();
    layer.addComponent(std::move(made));
    return raw;
  }

  // A layer with nothing of its own, over all of the canvas.
  static PhLayer *empty(PhLayer &in) {
    PhLayer *made = in.createChild("Layer");
    made->setSize({kSize, kSize});
    return made;
  }
  // Of one colour, from `left` to `right` in pixels and all the way down.
  static PhLayer *rect(PhLayer &in, float left, float right,
                       const PhColor &color) {
    PhLayer *made = in.createChild("Rect");
    made->setSize({right - left, kSize});
    made->setPosition({(left + right - kSize) * 0.5f, 0.0f});
    add<PhRendererLayerComponent>(*made)->setTint(color);
    return made;
  }

  // The canvas as it is now, from its left to its right along the middle.
  std::vector<PhColor> row() {
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = shown->renderToTexture(width, height);
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!texture || !gpu || width != kSize || height != kSize)
      return {};
    auto commands = gpu->device()->acquireCommandBuffer();
    std::vector<PhColor> out;
    if (texture->format() == PhGpuTextureFormat::RGBA16F) {
      std::vector<uint16_t> halves(4 * kSize * kSize);
      if (!commands || !texture->download(*commands, halves.data()))
        return {};
      for (size_t i = 4 * kSize * (kSize / 2); out.size() < kSize; i += 4)
        out.emplace_back(halfToFloat(halves[i]), halfToFloat(halves[i + 1]),
                         halfToFloat(halves[i + 2]),
                         halfToFloat(halves[i + 3]));
      return out;
    }
    PhImage image(width, height, PhImage::Format::RGBA8);
    if (!commands || !phDownload8Bits(*commands, *texture, image.data()))
      return {};
    for (int x = 0; x < kSize; ++x)
      out.push_back(image.getPixel(x, kSize / 2));
    return out;
  }

  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  PhCanvasLayerComponent *shown = nullptr;
};

bool PhGroupLayerRender::_engineReady = false;

const PhColor kWhite(1.0f, 1.0f, 1.0f, 1.0f);

} // namespace

// Two that lie over one another fade as one, and each on its own without.
TEST_F(PhGroupLayerRender, FadesAllInItAsOne) {
  PhLayer *group = empty(*canvas);
  rect(*group, 0, 40, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  rect(*group, 24, 64, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  group->setOpacity(0.5f);
  auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[8].r, 1.0f, kNear) << "a layer that only holds others";

  add<PhGroupLayerComponent>(*group);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[8].r, 0.5f, kNear);
  EXPECT_NEAR(pixels[32].r, 0.0f, kNear) << "the lower one shows through";
  EXPECT_NEAR(pixels[32].g, 0.5f, kNear);
  EXPECT_NEAR(pixels[56].g, 0.5f, kNear);

  group->setOpacity(0.0f);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[32].g, 0.0f, kNear);
}

// What the layer draws itself is in the picture, and faded once.
TEST_F(PhGroupLayerRender, FadesItsOwnContentOnce) {
  PhLayer *group = rect(*canvas, 0, 40, kWhite);
  group->setOpacity(0.5f);
  add<PhGroupLayerComponent>(*group);
  PhLayer *inner = group->createChild("Inner");
  inner->setSize({16, kSize});
  add<PhRendererLayerComponent>(*inner)->setTint(
      PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  inner->setOpacity(0.5f);
  auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[4].r, 0.5f, kNear);
  EXPECT_NEAR(pixels[20].r, 0.25f, kNear);
  EXPECT_NEAR(pixels[20].b, 0.5f, kNear);

  // One in another: each fades what it is of.
  add<PhGroupLayerComponent>(*inner);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[20].r, 0.25f, kNear);
  EXPECT_NEAR(pixels[20].b, 0.5f, kNear);
}

// Nothing is lost by it: not at the edges of what is turned, nor over what is
// already there.
TEST_F(PhGroupLayerRender, LooksTheSameWithNothingToDo) {
  rect(*canvas, 0, 30, PhColor(0.2f, 0.6f, 0.4f, 1.0f));
  PhLayer *group = empty(*canvas);
  PhLayer *turned = rect(*group, 20, 50, PhColor(0.9f, 0.5f, 0.1f, 1.0f));
  turned->setRotation(17.0f);
  rect(*canvas, 44, 60, PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  const auto without = row();
  add<PhGroupLayerComponent>(*group);
  const auto with = row();
  ASSERT_EQ(without.size(), kSize);
  ASSERT_EQ(with.size(), kSize);
  for (size_t x = 0; x < kSize; ++x) {
    EXPECT_NEAR(with[x].r, without[x].r, kNear) << x;
    EXPECT_NEAR(with[x].g, without[x].g, kNear) << x;
    EXPECT_NEAR(with[x].b, without[x].b, kNear) << x;
  }
}

// As the W3C's Compositing and Blending has them, for one that covers all and
// for one that covers half.
TEST_F(PhGroupLayerRender, BlendsWithWhatIsUnderIt) {
  const PhColor below(0.7f, 0.3f, 0.5f, 1.0f), above(0.4f, 0.8f, 0.5f, 1.0f);
  rect(*canvas, 0, 40, below);
  PhLayer *group = rect(*canvas, 20, 64, above);
  auto *how = add<PhGroupLayerComponent>(*group);
  const auto hard = [](float s, float d) {
    return s <= 0.5f ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d);
  };
  struct Case {
    Blend blend;
    std::function<float(float, float)> of;
  };
  const Case cases[] = {
      {Blend::Normal, [](float s, float) { return s; }},
      {Blend::Multiply, [](float s, float d) { return s * d; }},
      {Blend::Screen, [](float s, float d) { return s + d - s * d; }},
      {Blend::Overlay, [&](float s, float d) { return hard(d, s); }},
      {Blend::Darken, [](float s, float d) { return std::min(s, d); }},
      {Blend::Lighten, [](float s, float d) { return std::max(s, d); }},
      {Blend::ColorDodge,
       [](float s, float d) { return std::min(1.0f, d / (1 - s)); }},
      {Blend::ColorBurn,
       [](float s, float d) { return 1 - std::min(1.0f, (1 - d) / s); }},
      {Blend::HardLight, hard},
      {Blend::Difference, [](float s, float d) { return std::abs(s - d); }},
      {Blend::Exclusion, [](float s, float d) { return s + d - 2 * s * d; }},
      {Blend::Add, [](float s, float d) { return std::min(1.0f, s + d); }},
  };
  for (const Case &each : cases)
    for (const float opacity : {1.0f, 0.5f}) {
      SCOPED_TRACE(static_cast<int>(each.blend) * 10 + (opacity < 1.0f));
      how->setBlendMode(each.blend);
      group->setOpacity(opacity);
      const auto pixels = row();
      ASSERT_EQ(pixels.size(), kSize);
      const auto expected = [&](float s, float d) {
        if (each.blend == Blend::Add)
          return std::min(1.0f, d + s * opacity);
        return d * (1 - opacity) + each.of(s, d) * opacity;
      };
      EXPECT_NEAR(pixels[30].r, expected(above.r, below.r), 0.012f);
      EXPECT_NEAR(pixels[30].g, expected(above.g, below.g), 0.012f);
      EXPECT_NEAR(pixels[30].b, expected(above.b, below.b), 0.012f);
      EXPECT_NEAR(pixels[8].r, below.r, kNear) << "where it is not";
    }
  // Over nothing at all it is as it is.
  shown->setBackgroundColor(PhColor::Transparent);
  how->setBlendMode(Blend::Multiply);
  group->setOpacity(1.0f);
  const auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[56].g, above.g, kNear);
  EXPECT_NEAR(pixels[56].a, 1.0f, kNear);
}

// Both seen through, on a canvas that is nothing itself: as much of each as the
// other leaves, and where both are what the blend makes of them. In linear
// light the blend still looks at the signal.
TEST_F(PhGroupLayerRender, BlendsWithWhatIsSeenThrough) {
  const PhColor below(0.7f, 0.3f, 0.5f, 0.6f), above(0.4f, 0.8f, 0.25f, 0.7f);
  shown->setBackgroundColor(PhColor::Transparent);
  rect(*canvas, 0, 40, below);
  PhLayer *group = rect(*canvas, 20, 64, above);
  auto *how = add<PhGroupLayerComponent>(*group);
  struct Case {
    Blend blend;
    std::function<float(float, float)> of;
  };
  const Case cases[] = {
      {Blend::Multiply, [](float s, float d) { return s * d; }},
      {Blend::Screen, [](float s, float d) { return s + d - s * d; }},
      {Blend::Exclusion, [](float s, float d) { return s + d - 2 * s * d; }},
      {Blend::Overlay,
       [](float s, float d) {
         return d <= 0.5f ? 2 * s * d : 1 - 2 * (1 - s) * (1 - d);
       }},
  };
  for (const bool isHdr : {false, true}) {
    scene.setColorMode(isHdr ? PhSceneColorMode::Hdr : PhSceneColorMode::Sdr);
    const auto held = [&](float signal) {
      return isHdr ? std::pow(signal, 2.2f) : signal;
    };
    for (const Case &each : cases) {
      SCOPED_TRACE(static_cast<int>(each.blend) * 10 + isHdr);
      how->setBlendMode(each.blend);
      const auto pixels = row();
      ASSERT_EQ(pixels.size(), kSize);
      const auto expected = [&](float s, float d) {
        return held(s) * above.a * (1 - below.a) +
               held(d) * below.a * (1 - above.a) +
               held(each.of(s, d)) * above.a * below.a;
      };
      EXPECT_NEAR(pixels[30].r, expected(above.r, below.r), 0.012f);
      EXPECT_NEAR(pixels[30].g, expected(above.g, below.g), 0.012f);
      EXPECT_NEAR(pixels[30].b, expected(above.b, below.b), 0.012f);
      EXPECT_NEAR(pixels[30].a, 0.88f, kNear);
      EXPECT_NEAR(pixels[8].r, held(below.r) * below.a, 0.012f);
      EXPECT_NEAR(pixels[8].a, below.a, kNear);
      EXPECT_NEAR(pixels[56].g, held(above.g) * above.a, 0.012f);
      EXPECT_NEAR(pixels[56].a, above.a, kNear);
    }
  }
}

// What comes after a blended one lies over it, and it over what came before.
TEST_F(PhGroupLayerRender, KeepsTheOrderOfLayers) {
  rect(*canvas, 0, 64, PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  for (const float left : {0.0f, 16.0f, 32.0f}) {
    PhLayer *group = rect(*canvas, left, 64, PhColor(0.5f, 0.5f, 0.5f, 1.0f));
    add<PhGroupLayerComponent>(*group)->setBlendMode(Blend::Multiply);
  }
  rect(*canvas, 48, 64, PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  const auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[8].r, 0.25f, 0.01f);
  EXPECT_NEAR(pixels[24].r, 0.125f, 0.01f);
  EXPECT_NEAR(pixels[40].r, 0.0625f, 0.01f);
  EXPECT_NEAR(pixels[56].b, 1.0f, kNear);
  EXPECT_NEAR(pixels[56].r, 0.0f, kNear);
}

TEST_F(PhGroupLayerRender, IsCutOutByItsMatte) {
  PhLayer *group = empty(*canvas);
  rect(*group, 0, 64, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  PhLayer *matte = rect(*group, 0, 32, PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  auto *how = add<PhGroupLayerComponent>(*group);
  how->setMatte(PhRef<PhLayer>(matte));
  const auto left = [&](Matte mode) {
    how->setMatteMode(mode);
    const auto pixels = row();
    return pixels.size() == kSize
               ? std::vector<float>{pixels[16].g, pixels[48].g, pixels[16].r}
               : std::vector<float>{-1.0f, -1.0f, -1.0f};
  };
  const auto expect = [&](Matte mode, float in, float out) {
    SCOPED_TRACE(static_cast<int>(mode));
    const auto green = left(mode);
    EXPECT_NEAR(green[0], in, 0.012f);
    EXPECT_NEAR(green[1], out, 0.012f);
    if (mode != Matte::None) {
      EXPECT_NEAR(green[2], 0.0f, kNear) << "the matte itself is seen";
    }
  };
  expect(Matte::Alpha, 1.0f, 0.0f);
  expect(Matte::InvertedAlpha, 0.0f, 1.0f);
  expect(Matte::Luma, 0.5f, 0.0f);
  expect(Matte::InvertedLuma, 0.5f, 1.0f);
  // Without one it is a layer like the others.
  expect(Matte::None, 0.5f, 1.0f);
}

// Larger, smaller and out of focus: a matte is a layer, and has all that layers
// have.
TEST_F(PhGroupLayerRender, AMatteIsGrownAndFeathered) {
  PhLayer *group = empty(*canvas);
  rect(*group, 0, 64, kWhite);
  PhLayer *matte = empty(*group);
  matte->setSize({24.0f, 200.0f});
  add<PhRendererLayerComponent>(*matte);
  add<PhShapeLayerComponent>(*matte)->setKind(
      PhShapeLayerComponent::Kind::Rectangle);
  add<PhGroupLayerComponent>(*group)->setMatte(PhRef<PhLayer>(matte));
  scene.load(); // its content is brought up to date from then on
  scene.advanceContent(0.5);
  auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[17].r, 0.0f, kNear);
  EXPECT_NEAR(pixels[22].r, 1.0f, kNear);

  auto *grown = add<PhShapeOffsetLayerComponent>(*matte);
  grown->setAmount(6.0f);
  scene.advanceContent(1.0);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[12].r, 0.0f, kNear);
  EXPECT_NEAR(pixels[16].r, 1.0f, kNear);
  grown->setAmount(-6.0f);
  scene.advanceContent(2.0);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[24].r, 0.0f, kNear);
  EXPECT_NEAR(pixels[28].r, 1.0f, kNear);

  grown->setAmount(0.0f);
  add<PhBlurLayerComponent>(*matte)->setRadius(8.0f);
  scene.advanceContent(3.0);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR((pixels[19].r + pixels[20].r) * 0.5f, 0.5f, 0.03f);
  EXPECT_GT(pixels[17].r, 0.05f);
  EXPECT_LT(pixels[22].r, 0.95f);
  EXPECT_GT(pixels[32].r, 0.95f);
}

// One elsewhere is seen where it is as well, until it is hidden.
TEST_F(PhGroupLayerRender, AMatteElsewhereIsALayerToo) {
  PhLayer *matte = rect(*canvas, 0, 32, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  PhLayer *group = rect(*canvas, 16, 64, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  add<PhGroupLayerComponent>(*group)->setMatte(PhRef<PhLayer>(matte));
  auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[8].r, 1.0f, kNear);
  EXPECT_NEAR(pixels[24].g, 1.0f, kNear);
  EXPECT_NEAR(pixels[48].g, 0.0f, kNear);
  matte->setActive(false);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[8].r, 0.0f, kNear);
  EXPECT_NEAR(pixels[24].g, 1.0f, kNear);
  EXPECT_NEAR(pixels[48].g, 0.0f, kNear);
}

// Two that cut one another, and one cut by what it is in: neither goes on for
// ever.
TEST_F(PhGroupLayerRender, AMatteThatNeedsTheGroupComesToAnEnd) {
  PhLayer *outer = empty(*canvas);
  PhLayer *one = rect(*outer, 0, 40, PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  PhLayer *two = rect(*outer, 24, 64, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  auto *first = add<PhGroupLayerComponent>(*one);
  first->setMatte(PhRef<PhLayer>(two));
  add<PhGroupLayerComponent>(*two)->setMatte(PhRef<PhLayer>(one));
  EXPECT_EQ(row().size(), kSize);
  add<PhGroupLayerComponent>(*outer)->setMatte(PhRef<PhLayer>(one));
  EXPECT_EQ(row().size(), kSize);
  first->setMatte(PhRef<PhLayer>(outer));
  EXPECT_EQ(row().size(), kSize);
  first->setMatte(PhRef<PhLayer>(one));
  EXPECT_EQ(first->matteLayer(), nullptr);
  first->setMatte(PhRef<PhLayer>(canvas));
  EXPECT_EQ(first->matteLayer(), nullptr);
}

// Without a Group beside it: a blur makes one picture of the layer itself.
TEST_F(PhGroupLayerRender, ABlurSpreadsAllInItAndLosesNothing) {
  PhLayer *layer = empty(*canvas);
  rect(*layer, 24, 32, kWhite);
  rect(*layer, 32, 40, kWhite);
  auto *blur = add<PhBlurLayerComponent>(*layer);
  for (const float radius : {0.0f, 4.0f, 8.0f, 14.0f}) {
    SCOPED_TRACE(radius);
    blur->setRadius(radius);
    const auto pixels = row();
    ASSERT_EQ(pixels.size(), kSize);
    float sum = 0.0f;
    for (const PhColor &each : pixels)
      sum += each.r;
    EXPECT_NEAR(sum, 16.0f, 0.35f);
    for (size_t x = 0; x < kSize; ++x) {
      // A box out of focus: the difference of two error functions.
      const float sigma = std::max(radius * 0.5f, 1e-3f) * std::sqrt(2.0f);
      const float at = static_cast<float>(x) + 0.5f;
      const float expected = 0.5f * (std::erf((at - 24.0f) / sigma) -
                                     std::erf((at - 40.0f) / sigma));
      EXPECT_NEAR(pixels[x].r, expected, 0.02f) << x;
    }
  }
}

// It is of the layer's own pixels: twice as large, it spreads twice as far.
TEST_F(PhGroupLayerRender, ABlurGrowsWithItsLayer) {
  PhLayer *layer = empty(*canvas);
  add<PhBlurLayerComponent>(*layer)->setRadius(8.0f);
  rect(*layer, -200, 32, kWhite);
  for (const float scale : {1.0f, 2.0f}) {
    SCOPED_TRACE(scale);
    layer->setScale({scale, scale});
    const auto pixels = row();
    ASSERT_EQ(pixels.size(), kSize);
    for (size_t x = 24; x < 56; ++x) {
      const float at = (static_cast<float>(x) + 0.5f - 32.0f) / (4.0f * scale);
      EXPECT_NEAR(pixels[x].r, 0.5f * std::erfc(at / std::sqrt(2.0f)), 0.015f)
          << x;
    }
  }
}
// What fills the canvas goes on beyond it: its edges do not go dark. The same
// on the canvas itself.
TEST_F(PhGroupLayerRender, ABlurLeavesTheEdgesOfTheCanvasAlone) {
  PhLayer *layer = rect(*canvas, 0, 64, PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  add<PhBlurLayerComponent>(*layer)->setRadius(30.0f);
  auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels.front().r, 0.8f, 0.01f);
  EXPECT_NEAR(pixels.back().r, 0.8f, 0.01f);

  rect(*canvas, 32, 64, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  add<PhBlurLayerComponent>(*canvas)->setRadius(16.0f);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels.front().r, 0.8f, 0.01f);
  EXPECT_NEAR(pixels[32].r, 0.4f, 0.03f);
  EXPECT_NEAR(pixels.back().r, 0.0f, 0.01f);
}

// The light of a layer's glow, and not of the others'.
TEST_F(PhGroupLayerRender, AGlowIsOfItsLayerAlone) {
  rect(*canvas, 0, 8, kWhite);
  const auto without = row();
  PhLayer *layer = rect(*canvas, 52, 56, kWhite);
  auto *glow = add<PhGlowLayerComponent>(*layer);
  glow->setIntensity(1.0f);
  glow->setRadius(0.2f);
  const auto pixels = row();
  ASSERT_EQ(without.size(), kSize);
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(without[49].r, 0.0f, kNear);
  EXPECT_GT(pixels[49].r, 0.05f);
  EXPECT_GT(pixels[59].r, 0.05f);
  EXPECT_NEAR(pixels[54].r, 1.0f, kNear);
  EXPECT_LT(pixels[12].r, pixels[49].r * 0.5f) << "the other one glows";
}

// Light above white is still there after a blend that has nothing to say of it.
TEST_F(PhGroupLayerRender, WorksInTheLinearLightOfAnHdrScene) {
  scene.setColorMode(PhSceneColorMode::Hdr);
  rect(*canvas, 0, 40, PhColor(1.5f, 0.5f, 0.0f, 1.0f));
  PhLayer *group = rect(*canvas, 20, 64, PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto *how = add<PhGroupLayerComponent>(*group);
  const auto linear = [](float signal) { return std::pow(signal, 2.2f); };
  how->setBlendMode(Blend::Screen);
  auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[8].r, linear(1.5f), 0.01f);
  EXPECT_NEAR(pixels[30].r, linear(1.5f), 0.02f);
  EXPECT_NEAR(pixels[30].g, linear(0.5f), 0.005f);

  // The same blend looks the same as in an SDR scene.
  group->getComponent<PhRendererLayerComponent>()->setTint(
      PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  how->setBlendMode(Blend::Overlay);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[30].g, linear(0.8f), 0.01f); // 2 * 0.8 * 0.5
  EXPECT_NEAR(pixels[30].b, 0.0f, 0.005f);

  how->setBlendMode(Blend::Normal);
  group->setOpacity(0.5f);
  pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[30].b, linear(0.8f) * 0.5f, 0.005f);
}

// Light that adds up in a group covers what is under it once, and no more.
TEST_F(PhGroupLayerRender, AddedLightTakesNothingFromWhatIsUnderIt) {
  scene.setColorMode(PhSceneColorMode::Hdr);
  rect(*canvas, 0, 64, PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  PhLayer *group = empty(*canvas);
  add<PhGroupLayerComponent>(*group);
  rect(*group, 0, 64, kWhite);
  rect(*group, 0, 20, kWhite)
      ->getComponent<PhRendererLayerComponent>()
      ->setBlendMode(PhBlendMode2d::Additive);
  PhLayer *inner = rect(*group, 40, 64, kWhite);
  add<PhGroupLayerComponent>(*inner)->setBlendMode(Blend::Add);
  const auto pixels = row();
  ASSERT_EQ(pixels.size(), kSize);
  EXPECT_NEAR(pixels[10].r, 2.0f, 0.01f);
  EXPECT_NEAR(pixels[30].r, 1.0f, 0.01f);
  EXPECT_NEAR(pixels[52].r, 2.0f, 0.01f);
  for (const int x : {10, 30, 52})
    EXPECT_NEAR(pixels[x].a, 1.0f, 0.01f) << x;
}

// Its textures are there for as long as it draws, and few of them.
TEST_F(PhGroupLayerRender, UsesTheSameTexturesAgain) {
  ASSERT_TRUE(phWaitForEmptyTexturePool());
  for (int i = 0; i < 40; ++i) {
    PhLayer *group = rect(*canvas, 0, 64, PhColor(0.5f, 0.5f, 0.5f, 0.1f));
    add<PhGroupLayerComponent>(*group)->setBlendMode(i % 2 ? Blend::Screen
                                                           : Blend::Normal);
    add<PhBlurLayerComponent>(*group)->setRadius(3.0f);
  }
  EXPECT_EQ(row().size(), kSize);
  const uint64_t one = PhTexturePool::bytes();
  for (int i = 0; i < 5; ++i)
    EXPECT_EQ(row().size(), kSize);
  EXPECT_EQ(PhTexturePool::bytes(), one);
  EXPECT_LE(one, uint64_t{4 * kSize * kSize} * 64);
}

// The matte is found again in what was saved.
TEST_F(PhGroupLayerRender, IsSavedWithItsMatte) {
  PhLayer *group = empty(*canvas);
  rect(*group, 0, 64, kWhite);
  PhLayer *matte = rect(*group, 0, 32, kWhite);
  matte->setName("Matte");
  auto *how = add<PhGroupLayerComponent>(*group);
  how->setMatte(PhRef<PhLayer>(matte));
  how->setMatteMode(Matte::InvertedLuma);
  how->setBlendMode(Blend::SoftLight);
  add<PhBlurLayerComponent>(*group)->setRadius(7.0f);
  const auto copy = PhSceneCompositeArchive::instantiateLayer(
      PhSceneCompositeArchive::saveLayer(*group));
  ASSERT_NE(copy, nullptr);
  const auto *made = copy->getComponent<PhGroupLayerComponent>();
  ASSERT_NE(made, nullptr);
  EXPECT_EQ(made->matteLayer(), copy->findChild("Matte"));
  EXPECT_NE(made->matteLayer(), nullptr);
  EXPECT_EQ(made->matteMode(), Matte::InvertedLuma);
  EXPECT_EQ(made->blendMode(), Blend::SoftLight);
  EXPECT_FLOAT_EQ(copy->getComponent<PhBlurLayerComponent>()->radius(), 7.0f);
}
