#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhTexturePool.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhMotionBlurLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShineLayerComponent.hpp>
#include <scene/composite/components/PhWipeLayerComponent.hpp>
#include "PhCanvasPixels.hpp"
#include "PhTexturePoolTesting.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <Eigen/Core>
#include <gtest/gtest.h>

// The picture of a group is only as large as what is in it. What comes of it is
// what comes of one as large as the canvas: which it is as soon as something in
// it does not say where it draws.
namespace {

using Blend = PhGroupLayerComponent::BlendMode;
using Matte = PhGroupLayerComponent::MatteMode;

// Draws nothing, and does not say so.
class Anywhere : public PhLayerComponent {
public:
  bool draws2d() const override { return true; }
};

class PhGroupPictureRender : public ::testing::Test {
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

  // A canvas of its own for each case, with stripes to blend with.
  struct Stage {
    PhSceneComposite scene;
    PhLayer *canvas = nullptr;
    PhCanvasLayerComponent *shown = nullptr;
    double now = 1.0;

    Stage(float width, float height, bool isHdr = false) {
      if (isHdr)
        scene.setColorMode(PhSceneColorMode::Hdr);
      canvas = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
      canvas->setSize({width, height});
      shown = add<PhCanvasLayerComponent>(*canvas);
      shown->setBackgroundColor(PhColor(0.1f, 0.2f, 0.3f, 1.0f));
      for (int i = 0; i < 4; ++i)
        rect(*canvas, {(static_cast<float>(i) - 1.5f) * width * 0.25f, 0.0f},
             {width * 0.12f, height}, PhColor(0.6f, 0.4f, 0.1f, 1.0f));
      // Shapes are made from then on.
      scene.load();
    }

    void step() {
      now += 1.0 / scene.resolvedFps();
      scene.advanceContent(now);
    }

    // Four numbers a pixel, 0 to 1, or none.
    std::vector<float> picture() {
      scene.advanceContent(now);
      scene.beginRenderEpoch();
      int width = 0, height = 0;
      const auto texture = shown->renderToTexture(width, height);
      auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
      if (!texture || !gpu)
        return {};
      auto commands = gpu->device()->acquireCommandBuffer();
      const size_t count = size_t{4} * width * height;
      if (texture->format() == PhGpuTextureFormat::RGBA16F) {
        std::vector<Eigen::half> light(count);
        if (!commands || !texture->download(*commands, light.data()))
          return {};
        return {light.begin(), light.end()};
      }
      std::vector<uint8_t> bytes(count);
      if (!commands || !phDownload8Bits(*commands, *texture, bytes.data()))
        return {};
      std::vector<float> out(count);
      std::ranges::transform(bytes, out.begin(), [](uint8_t byte) {
        return static_cast<float>(byte) / 255.0f;
      });
      return out;
    }
  };

  template <typename Component> static Component *add(PhLayer &layer) {
    auto made = std::make_shared<Component>();
    auto *raw = made.get();
    layer.addComponent(std::move(made));
    return raw;
  }
  static PhLayer *layer(PhLayer &in, const PhVector2f &at,
                        const PhVector2f &size) {
    PhLayer *made = in.createChild("Layer");
    made->setSize(size);
    made->setPosition(at);
    return made;
  }
  static PhLayer *rect(PhLayer &in, const PhVector2f &at,
                       const PhVector2f &size, const PhColor &color) {
    PhLayer *made = layer(in, at, size);
    add<PhRendererLayerComponent>(*made)->setTint(color);
    return made;
  }
  static PhLayer *star(PhLayer &in, const PhVector2f &at,
                       const PhVector2f &size, const PhColor &color) {
    PhLayer *made = layer(in, at, size);
    auto *shape = add<PhShapeLayerComponent>(*made);
    shape->setKind(PhShapeLayerComponent::Kind::Star);
    shape->setFillColor(color);
    shape->setLineWidth(3.0f);
    shape->setLineColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    add<PhRendererLayerComponent>(*made);
    return made;
  }
  // A plain one and one of paths, turned, both seen through.
  static void fill(PhLayer &group) {
    rect(group, {-9.3f, 4.0f}, {40.0f, 21.0f}, PhColor(0.9f, 0.3f, 0.2f, 0.8f))
        ->setRotation(17.0f);
    star(group, {8.6f, -5.2f}, {33.0f, 33.0f}, PhColor(0.2f, 0.9f, 0.4f, 0.7f))
        ->setRotation(-31.0f);
  }

  // The same picture with its groups' as large as the canvas. `off` is by how
  // much a number of it may be another.
  void expectSame(Stage &stage, const std::vector<PhLayer *> &groups,
                  float off) {
    const std::vector<float> is = stage.picture();
    std::vector<PhLayerComponent *> added;
    for (PhLayer *group : groups)
      add<Anywhere>(*layer(*group, {0.0f, 0.0f}, {1.0f, 1.0f}));
    const std::vector<float> expected = stage.picture();
    ASSERT_FALSE(is.empty());
    ASSERT_EQ(is.size(), expected.size());
    // ⚠️ An edge that goes right through a sample of a pixel may lie on either
    // side of it: the numbers its corners come to are rounded elsewhere. That
    // is a part of a pixel, and hardly ever in any of them.
    constexpr float kSample = 0.13f;
    constexpr size_t kMostSamples = 24;
    float most = 0.0f;
    size_t others = 0;
    for (size_t i = 0; i < is.size(); ++i) {
      const float by = std::abs(is[i] - expected[i]);
      most = std::max(most, by);
      others += by > off + 1e-4f;
    }
    EXPECT_LE(most, std::max(kSample, off));
    EXPECT_LE(others, kMostSamples * groups.size()) << "of " << is.size();
    // And there is something to be seen of them.
    for (PhLayer *group : groups)
      group->setActive(false);
    if (seen)
      EXPECT_NE(stage.picture(), expected);
  }

  bool seen = true;
};

bool PhGroupPictureRender::_engineReady = false;

constexpr float kStep = 1.0f / 255.0f;
// Light is spread over the steps of 8 bits (dither.hlsli), and once more where
// all of it goes through a picture.
constexpr float kGlowOff = 2.0f * kStep;
struct Size {
  float width, height;
};
// One that does not halve evenly among them.
constexpr Size kSizes[] = {{640.0f, 360.0f}, {517.0f, 333.0f}};
// In the middle, across an edge, in a corner, and beyond.
std::vector<PhVector2f> placesOn(const Size &size) {
  const float x = size.width * 0.5f, y = size.height * 0.5f;
  return {{3.0f, -7.0f}, {-x + 60.0f, 20.0f}, {x - 4.0f, 11.0f},
          {-x, y},       {x - 30.0f, -y},     {-40.0f, -y - 8.0f}};
}

} // namespace

// ⚠️ Or all of these compare nothing but rectangles.
TEST_F(PhGroupPictureRender, ShowsItsShapes) {
  Stage stage(kSizes[0].width, kSizes[0].height);
  const auto without = stage.picture();
  star(*stage.canvas, {0.0f, 0.0f}, {60.0f, 60.0f},
       PhColor(0.2f, 0.9f, 0.4f, 1.0f));
  EXPECT_NE(stage.picture(), without);
}

TEST_F(PhGroupPictureRender, IsTheSameWhereverItIs) {
  for (const Size &size : kSizes)
    for (const PhVector2f &at : placesOn(size))
      for (const Blend blend : {Blend::Normal, Blend::Multiply, Blend::Add}) {
        SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()) +
                     " blend " + std::to_string(static_cast<int>(blend)));
        Stage stage(size.width, size.height);
        PhLayer *group = layer(*stage.canvas, at, {50.0f, 50.0f});
        group->setOpacity(0.8f);
        add<PhGroupLayerComponent>(*group)->setBlendMode(blend);
        fill(*group);
        expectSame(stage, {group}, 0.0f);
      }
}

TEST_F(PhGroupPictureRender, IsNoLargerThanItHasToBe) {
  ASSERT_TRUE(phWaitForEmptyTexturePool());
  Stage stage(2048.0f, 1024.0f);
  ASSERT_FALSE(stage.picture().empty());
  const uint64_t before = PhTexturePool::bytes();
  PhLayer *group = layer(*stage.canvas, {300.0f, 100.0f}, {50.0f, 50.0f});
  add<PhGroupLayerComponent>(*group);
  fill(*group);
  ASSERT_FALSE(stage.picture().empty());
  const uint64_t small = PhTexturePool::bytes() - before;
  add<Anywhere>(*group);
  ASSERT_FALSE(stage.picture().empty());
  const uint64_t large = PhTexturePool::bytes() - before - small;
  EXPECT_GT(small, 0u);
  EXPECT_LE(small * 32, large);
}

TEST_F(PhGroupPictureRender, IsTheSameOutOfFocus) {
  for (const Size &size : kSizes)
    for (const PhVector2f &at : placesOn(size))
      for (const float radius : {1.0f, 7.0f, 40.0f}) {
        SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()) +
                     " radius " + std::to_string(radius));
        Stage stage(size.width, size.height);
        PhLayer *group = layer(*stage.canvas, at, {50.0f, 50.0f});
        add<PhBlurLayerComponent>(*group)->setRadius(radius);
        fill(*group);
        expectSame(stage, {group}, 2.0f * kStep);
      }
}

TEST_F(PhGroupPictureRender, GlowsTheSame) {
  for (const bool isHdr : {false, true})
    for (const Size &size : kSizes)
      for (const PhVector2f &at : placesOn(size)) {
        SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()));
        Stage stage(size.width, size.height, isHdr);
        PhLayer *group = layer(*stage.canvas, at, {50.0f, 50.0f});
        auto *glow = add<PhGlowLayerComponent>(*group);
        glow->setThreshold(0.1f);
        glow->setIntensity(1.5f);
        fill(*group);
        expectSame(stage, {group}, kGlowOff);
      }
}

// The light around what is near is put over what is under it on its own.
TEST_F(PhGroupPictureRender, GlowsTheSameHoweverItIsPutOver) {
  enum With { Nothing, AMatte, AnInvertedMatte, AWipe, AGroupAround, Count };
  for (const bool isHdr : {false, true})
    for (const Blend blend :
         {Blend::Normal, Blend::Add, Blend::Multiply, Blend::Screen,
          Blend::Exclusion, Blend::Overlay, Blend::Difference})
      for (int with = 0; with < Count; ++with) {
        SCOPED_TRACE((isHdr ? "HDR, blend " : "blend ") +
                     std::to_string(static_cast<int>(blend)) + " with " +
                     std::to_string(with));
        Stage stage(kSizes[1].width, kSizes[1].height, isHdr);
        PhLayer *in = stage.canvas;
        if (with == AGroupAround) {
          in = layer(*stage.canvas, {10.0f, 5.0f}, {50.0f, 50.0f});
          in->setOpacity(0.7f);
          add<PhGroupLayerComponent>(*in);
          rect(*in, {90.0f, 0.0f}, {150.0f, 90.0f},
               PhColor(0.4f, 0.5f, 0.2f, 0.9f));
        }
        PhLayer *group = layer(*in, {-60.0f, 20.0f}, {50.0f, 50.0f});
        group->setOpacity(0.8f);
        auto *how = add<PhGroupLayerComponent>(*group);
        how->setBlendMode(blend);
        auto *glow = add<PhGlowLayerComponent>(*group);
        glow->setThreshold(0.1f);
        glow->setRadius(1.0f);
        glow->setIntensity(2.0f);
        fill(*group);
        if (with == AMatte || with == AnInvertedMatte) {
          PhLayer *matte = rect(*stage.canvas, {20.0f, 10.0f}, {200.0f, 150.0f},
                                PhColor(0.8f, 0.7f, 0.2f, 0.9f));
          matte->setActive(false);
          how->setMatte(PhRef<PhLayer>(matte));
          how->setMatteMode(with == AMatte ? Matte::Alpha
                                           : Matte::InvertedLuma);
        }
        if (with == AWipe) {
          auto *wipe = add<PhWipeLayerComponent>(*group);
          wipe->setProgress(0.6f);
          wipe->setSoftness(0.5f);
          add<PhShineLayerComponent>(*group)->setProgress(0.4f);
        }
        expectSame(stage, {group}, kGlowOff);
      }
}

// Going outwards it gets less and less until there is none, in steps nobody
// sees: over the dark, where its end would show, and over what is bright.
TEST_F(PhGroupPictureRender, AGlowFadesOutWithoutAnEdge) {
  constexpr int kWidth = 1600, kHeight = 800, kBlock = 16;
  enum Way { InTwoParts, AsAWhole, InAGroup, Count };
  for (const bool isHdr : {false, true})
    for (const float under : {0.0f, 0.8f})
      for (int way = 0; way < Count; ++way) {
        SCOPED_TRACE((isHdr ? "HDR, over " : "over ") + std::to_string(under) +
                     " way " + std::to_string(way));
        Stage stage(kWidth, kHeight, isHdr);
        for (const auto &child : stage.canvas->children())
          child->setOpacity(0.0f);
        stage.shown->setBackgroundColor(PhColor(under, under, under, 1.0f));
        const std::vector<float> without = stage.picture();
        PhLayer *in = stage.canvas;
        if (way == InAGroup) {
          in = layer(*stage.canvas, {0.0f, 0.0f}, {50.0f, 50.0f});
          add<PhGroupLayerComponent>(*in);
        }
        PhLayer *thing = rect(*in, {-600.0f, 0.0f}, {100.0f, 100.0f},
                              PhColor(0.4f, 0.8f, 1.0f, 1.0f));
        add<PhGlowLayerComponent>(*thing);
        if (way == AsAWhole)
          add<Anywhere>(*thing);
        const std::vector<float> is = stage.picture();
        ASSERT_EQ(is.size(), size_t{4} * kWidth * kHeight);
        ASSERT_EQ(without.size(), is.size());
        // By how many 255ths of what a screen shows a block is another, for
        // each of the three colours.
        const auto shown = [&](float held) {
          return 255.0 * (isHdr ? std::pow(std::max(held, 0.0f), 1.0 / 2.2)
                                : static_cast<double>(held));
        };
        for (int channel = 0; channel < 3; ++channel) {
          std::vector<double> steps;
          for (int x = 300; x + kBlock <= kWidth; x += kBlock) {
            double sum = 0.0;
            for (int i = 0; i < kBlock * kBlock; ++i) {
              const size_t at = (size_t{kWidth} * (kHeight / 2 + i / kBlock) +
                                 x + i % kBlock) *
                                    4 +
                                channel;
              sum += shown(is[at]) - shown(without[at]);
            }
            steps.push_back(sum / (kBlock * kBlock));
          }
          double most = 0.0;
          for (size_t i = 1; i < steps.size(); ++i)
            if (std::abs(steps[i]) < 2.5)
              most = std::max(most, std::abs(steps[i] - steps[i - 1]));
          if (under == 0.0f)
            EXPECT_GT(steps.front(), 2.5) << "nothing to look at";
          EXPECT_LE(std::abs(steps.back()), 0.05);
          EXPECT_LE(most, 0.7) << "channel " << channel;
        }
      }
}

// Nor is there a picture as large as the canvas for its light.
TEST_F(PhGroupPictureRender, AGlowTakesNoPictureOfTheCanvas) {
  ASSERT_TRUE(phWaitForEmptyTexturePool());
  Stage stage(2000.0f, 1000.0f);
  ASSERT_FALSE(stage.picture().empty());
  const uint64_t before = PhTexturePool::bytes();
  PhLayer *group = layer(*stage.canvas, {300.0f, 100.0f}, {50.0f, 50.0f});
  add<PhGlowLayerComponent>(*group);
  fill(*group);
  ASSERT_FALSE(stage.picture().empty());
  // The steps of the light are a third of one of 16 bits. ⚠️ Those that other
  // tests left may be let go of meanwhile: there can be less than before.
  EXPECT_LT(PhTexturePool::bytes(), before + uint64_t{2000} * 1000 * 4);
}

TEST_F(PhGroupPictureRender, WipesAndShinesGoOverItTheSame) {
  for (const PhVector2f &at : placesOn(kSizes[1])) {
    SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()));
    Stage stage(kSizes[1].width, kSizes[1].height);
    PhLayer *group = layer(*stage.canvas, at, {50.0f, 50.0f});
    auto *wipe = add<PhWipeLayerComponent>(*group);
    wipe->setAngle(30.0f);
    wipe->setProgress(0.7f);
    wipe->setSoftness(0.3f);
    auto *shine = add<PhShineLayerComponent>(*group);
    shine->setProgress(0.4f);
    fill(*group);
    expectSame(stage, {group}, kStep);
  }
}

TEST_F(PhGroupPictureRender, IsCutOutTheSame) {
  for (const Matte mode :
       {Matte::Alpha, Matte::InvertedAlpha, Matte::Luma, Matte::InvertedLuma})
    for (const bool isWithin : {false, true})
      for (const PhVector2f &at : placesOn(kSizes[0])) {
        SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()) +
                     " matte " + std::to_string(static_cast<int>(mode)));
        Stage stage(kSizes[0].width, kSizes[0].height);
        PhLayer *group = layer(*stage.canvas, at, {50.0f, 50.0f});
        fill(*group);
        PhLayer *matte =
            star(isWithin ? *group : *stage.canvas,
                 isWithin ? PhVector2f(9.0f, 3.0f)
                          : PhVector2f(at.x() + 9.0f, at.y() + 3.0f),
                 {30.0f, 30.0f}, PhColor(0.8f, 0.7f, 0.2f, 0.9f));
        if (!isWithin)
          matte->setActive(false);
        auto *how = add<PhGroupLayerComponent>(*group);
        how->setMatte(PhRef<PhLayer>(matte));
        how->setMatteMode(mode);
        // Of the matte alone, and then of both.
        const auto is = stage.picture();
        add<Anywhere>(*matte);
        EXPECT_EQ(stage.picture(), is);
        seen = false;
        expectSame(stage, {group}, 0.0f);
      }
}

// Matte with nothing in it: all of the group is left by the inverted one.
TEST_F(PhGroupPictureRender, AnEmptyMatteCutsAllOrNothing) {
  for (const Matte mode : {Matte::Alpha, Matte::InvertedAlpha}) {
    Stage stage(kSizes[0].width, kSizes[0].height);
    const auto without = stage.picture();
    PhLayer *group = layer(*stage.canvas, {20.0f, 0.0f}, {50.0f, 50.0f});
    fill(*group);
    auto *how = add<PhGroupLayerComponent>(*group);
    const auto whole = stage.picture();
    PhLayer *matte = layer(*stage.canvas, {0.0f, 0.0f}, {10.0f, 10.0f});
    how->setMatte(PhRef<PhLayer>(matte));
    how->setMatteMode(mode);
    EXPECT_EQ(stage.picture(), mode == Matte::Alpha ? without : whole);
  }
}

TEST_F(PhGroupPictureRender, GroupsInGroupsAreTheSame) {
  for (const PhVector2f &at : placesOn(kSizes[1])) {
    SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()));
    Stage stage(kSizes[1].width, kSizes[1].height);
    PhLayer *outer = layer(*stage.canvas, at, {50.0f, 50.0f});
    add<PhGroupLayerComponent>(*outer)->setBlendMode(Blend::Screen);
    fill(*outer);
    PhLayer *inner = layer(*outer, {60.0f, 30.0f}, {50.0f, 50.0f});
    add<PhGroupLayerComponent>(*inner)->setBlendMode(Blend::Overlay);
    fill(*inner);
    PhLayer *soft = layer(*outer, {-50.0f, -20.0f}, {50.0f, 50.0f});
    add<PhBlurLayerComponent>(*soft)->setRadius(6.0f);
    fill(*soft);
    PhLayer *last = layer(*inner, {-10.0f, 25.0f}, {50.0f, 50.0f});
    add<PhGroupLayerComponent>(*last);
    fill(*last);
    star(*outer, {0.0f, 10.0f}, {60.0f, 20.0f},
         PhColor(0.3f, 0.3f, 1.0f, 0.5f));
    expectSame(stage, {outer, inner, soft, last}, 2.0f * kStep);
  }
}

TEST_F(PhGroupPictureRender, IsDrawnOutAlongItsWayTheSame) {
  for (const float way : {6.0f, 40.0f, 55.0f}) {
    for (const PhVector2f &at : placesOn(kSizes[0])) {
      SCOPED_TRACE(std::to_string(at.x()) + ", " + std::to_string(at.y()) +
                   " way " + std::to_string(way));
      Stage stage(kSizes[0].width, kSizes[0].height);
      PhLayer *group =
          layer(*stage.canvas, {at.x() - way, at.y()}, {50.0f, 50.0f});
      auto *blur = add<PhMotionBlurLayerComponent>(*group);
      blur->setShutterAngle(360.0f);
      fill(*group);
      PhLayer *inner = layer(*group, {30.0f, 12.0f}, {50.0f, 50.0f});
      add<PhGroupLayerComponent>(*inner)->setBlendMode(Blend::Multiply);
      fill(*inner);
      stage.scene.start();
      stage.step();
      stage.step();
      group->setPosition(at);
      group->setRotation(12.0f);
      stage.step();
      ASSERT_TRUE(blur->moves());
      expectSame(stage, {group, inner}, 2.0f * kStep);
    }
  }
}

// One that is drawn out past the edge of the canvas takes a larger picture,
// while what comes after it in the group around it waits to be drawn.
TEST_F(PhGroupPictureRender, WhatComesAfterOneDrawnOutIsNotLost) {
  Stage stage(kSizes[0].width, kSizes[0].height);
  PhLayer *outer = layer(*stage.canvas, {-290.0f, 0.0f}, {50.0f, 50.0f});
  auto *how = add<PhGroupLayerComponent>(*outer);
  fill(*outer);
  PhLayer *moving = layer(*outer, {-10.0f, 60.0f}, {50.0f, 50.0f});
  auto *blur = add<PhMotionBlurLayerComponent>(*moving);
  blur->setShutterAngle(360.0f);
  for (int i = 0; i < 3; ++i)
    fill(*moving);
  PhLayer *after = layer(*outer, {10.0f, -60.0f}, {50.0f, 50.0f});
  fill(*after);
  stage.scene.start();
  stage.step();
  stage.step();
  moving->setPosition({-50.0f, 60.0f});
  stage.step();
  ASSERT_TRUE(blur->moves());
  const std::vector<float> is = stage.picture();
  how->setEnabled(false);
  const std::vector<float> expected = stage.picture();
  ASSERT_FALSE(is.empty());
  ASSERT_EQ(is.size(), expected.size());
  // Where edges meet a group is not quite what is drawn on the canvas itself.
  size_t others = 0;
  for (size_t i = 0; i < is.size(); ++i)
    others += std::abs(is[i] - expected[i]) > 4.0f * kStep;
  EXPECT_LE(others, 80u) << "of " << is.size();
}

// Blends that read what is under them share a picture of that, unless something
// was drawn where they are since it was taken. One that may be anywhere never
// does.
TEST_F(PhGroupPictureRender, EachReadsWhatIsUnderIt) {
  for (const bool isIn : {false, true}) {
    SCOPED_TRACE(isIn ? "in a group" : "on the canvas");
    Stage stage(kSizes[0].width, kSizes[0].height);
    PhLayer *in = stage.canvas;
    if (isIn) {
      in = layer(*stage.canvas, {0.0f, 0.0f}, {50.0f, 50.0f});
      add<PhGroupLayerComponent>(*in);
      rect(*in, {0.0f, 0.0f}, {600.0f, 300.0f},
           PhColor(0.4f, 0.5f, 0.2f, 0.9f));
    }
    std::vector<PhLayer *> groups;
    const auto blended = [&](const PhVector2f &at, Blend blend) {
      PhLayer *group = layer(*in, at, {50.0f, 50.0f});
      add<PhGroupLayerComponent>(*group)->setBlendMode(blend);
      fill(*group);
      groups.push_back(group);
    };
    // Three apart from one another, and then over each kind of thing that can
    // have been drawn since: a blended one, a plain one, a path, a group.
    blended({-200.0f, 80.0f}, Blend::Overlay);
    blended({0.0f, 80.0f}, Blend::Difference);
    blended({200.0f, 80.0f}, Blend::SoftLight);
    blended({-190.0f, 90.0f}, Blend::Overlay);
    rect(*in, {10.0f, 70.0f}, {30.0f, 30.0f}, PhColor(0.9f, 0.9f, 0.1f, 1.0f));
    blended({0.0f, 80.0f}, Blend::Darken);
    star(*in, {210.0f, 70.0f}, {40.0f, 40.0f}, PhColor(0.1f, 0.5f, 0.9f, 1.0f));
    blended({200.0f, 80.0f}, Blend::Overlay);
    blended({-200.0f, -80.0f}, Blend::Normal);
    blended({-195.0f, -75.0f}, Blend::Overlay);
    blended({0.0f, -80.0f}, Blend::Multiply);
    blended({5.0f, -75.0f}, Blend::Lighten);
    expectSame(stage, groups, 0.0f);
  }
}
