#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhBlurLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhShapeModifierLayerComponents.hpp>
#include <scene/composite/components/PhShapePartLayerComponents.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Layers drawn as paths, straight onto the canvas: they have to look as they do
// as meshes, and lie where they are in the order of the layers.
namespace {

constexpr int kSize = 128;
// Each of several over one another may be rounded the other way.
constexpr float kNear = 2.6f / 255.0f;

float halfToFloat(uint16_t half) {
  const int exponent = (half >> 10) & 0x1f;
  const auto mantissa = static_cast<float>(half & 0x3ff);
  const float value = exponent == 0
                          ? std::ldexp(mantissa, -24)
                          : std::ldexp(mantissa + 1024.0f, exponent - 25);
  return half & 0x8000 ? -value : value;
}

// One that has everything drawn as a mesh.
class MeshRenderer : public PhRendererLayerComponent {
public:
  bool drawPaths2d(PhVectorCanvas2d &, const PhMatrix4f &) override {
    return false;
  }
};
// One that counts what is drawn as a mesh after all.
class CountingRenderer : public PhRendererLayerComponent {
public:
  static inline int meshes = 0;
  void render2d(PhGpuCommandBuffer &commands, const PhMatrix4f &ortho,
                PhGpuTextureFormat format) override {
    ++meshes;
    PhRendererLayerComponent::render2d(commands, ortho, format);
  }
};

class PhPathLayerRender : public ::testing::Test {
protected:
  static bool _engineReady;
  bool asMeshes = false;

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
    CountingRenderer::meshes = 0;
  }

  template <typename Component> static Component *add(PhLayer &layer) {
    auto made = std::make_shared<Component>();
    auto *raw = made.get();
    layer.addComponent(std::move(made));
    return raw;
  }

  static PhLayer *layer(PhLayer &in, float x, float y, float width,
                        float height) {
    PhLayer *made = in.createChild("Layer");
    made->setSize({width, height});
    made->setPosition({x, y});
    return made;
  }
  // A star that crosses itself, a little inside of its layer.
  PhShapeLayerComponent *star(PhLayer &on, const PhColor &color) {
    renderer(on);
    auto *shape = add<PhShapeLayerComponent>(on);
    shape->setKind(PhShapeLayerComponent::Kind::Path);
    shape->setLineColor(PhColor::White);
    PhVectorShape2d outline;
    std::vector<PhVector2f> points;
    for (int i = 0; i < 5; ++i) {
      const float at = 0.3f + static_cast<float>(i) * 2.0f * 6.2831853f / 5.0f;
      points.push_back(
          {0.5f + 0.42f * std::cos(at), 0.5f + 0.42f * std::sin(at)});
    }
    outline.setPoints(points);
    shape->setVectorShape(outline);
    shape->setFillColor(color);
    return shape;
  }
  PhRendererLayerComponent *renderer(PhLayer &on) {
    if (asMeshes)
      return add<MeshRenderer>(on);
    return add<CountingRenderer>(on);
  }
  // Of one colour, and no path.
  static PhLayer *rect(PhLayer &in, float x, float y, float width, float height,
                       const PhColor &color) {
    PhLayer *made = layer(in, x, y, width, height);
    add<PhRendererLayerComponent>(*made)->setTint(color);
    return made;
  }

  // What `build` puts on a canvas.
  std::vector<PhColor> picture(const std::function<void(PhLayer &)> &build,
                               bool hdr = false) {
    PhSceneComposite scene;
    if (hdr)
      scene.setColorMode(PhSceneColorMode::Hdr);
    PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
    canvas->setSize({kSize, kSize});
    auto *shown = add<PhCanvasLayerComponent>(*canvas);
    shown->setBackgroundColor(PhColor(0.1f, 0.2f, 0.3f, 1.0f));
    build(*canvas);
    scene.load(); // its content is brought up to date from then on
    scene.advanceContent(0.1);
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
      for (size_t i = 0; i < halves.size(); i += 4)
        out.emplace_back(halfToFloat(halves[i]), halfToFloat(halves[i + 1]),
                         halfToFloat(halves[i + 2]),
                         halfToFloat(halves[i + 3]));
      return out;
    }
    std::vector<uint8_t> bytes(4 * kSize * kSize);
    if (!commands || !phDownload8Bits(*commands, *texture, bytes.data()))
      return {};
    for (size_t i = 0; i < bytes.size(); i += 4)
      out.emplace_back(bytes[i] / 255.0f, bytes[i + 1] / 255.0f,
                       bytes[i + 2] / 255.0f, bytes[i + 3] / 255.0f);
    return out;
  }

  // Both ways, which may differ in `edges` pixels: each cuts curves, ends and
  // corners into pieces of its own.
  void expectSame(const std::function<void(PhLayer &)> &build, int edges = 3,
                  bool hdr = false) {
    asMeshes = true;
    const auto meshes = picture(build, hdr);
    asMeshes = false;
    CountingRenderer::meshes = 0;
    const auto paths = picture(build, hdr);
    ASSERT_EQ(meshes.size(), kSize * kSize);
    ASSERT_EQ(paths.size(), kSize * kSize);
    int others = 0, drawn = 0;
    float most = 0.0f;
    for (size_t i = 0; i < paths.size(); ++i) {
      const float off = std::max({std::abs(paths[i].r - meshes[i].r),
                                  std::abs(paths[i].g - meshes[i].g),
                                  std::abs(paths[i].b - meshes[i].b),
                                  std::abs(paths[i].a - meshes[i].a)});
      others += off > (hdr ? 0.01f : kNear);
      most = std::max(most, off);
      drawn += std::abs(meshes[i].r - meshes[0].r) > 0.02f;
    }
    EXPECT_LE(others, edges) << "off by up to " << most;
    EXPECT_LE(most, 0.3f) << "more than a sample or two of an edge";
    EXPECT_GT(drawn, 100) << "nothing to compare";
  }

  static const PhColor &at(const std::vector<PhColor> &picture, int x, int y) {
    return picture[static_cast<size_t>(y) * kSize + static_cast<size_t>(x)];
  }
};

bool PhPathLayerRender::_engineReady = false;

const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kGreen(0.0f, 1.0f, 0.0f, 1.0f);

} // namespace

TEST_F(PhPathLayerRender, FillsAsAMeshDoes) {
  for (const bool hdr : {false, true}) {
    SCOPED_TRACE(hdr);
    expectSame(
        [&](PhLayer &canvas) {
          PhLayer *turned = layer(canvas, 10, -8, 100, 70);
          turned->setRotation(23.0f);
          turned->setScale({-1.1f, 0.9f});
          star(*turned, PhColor(0.9f, 0.4f, 0.2f, 0.8f));
          PhLayer *inner = layer(*turned, 5, 5, 60, 60);
          inner->setOpacity(0.5f);
          star(*inner, kGreen)
              ->setInterpolation(PhSplineInterpolation::CatmullRom);
          inner->getComponent<PhRendererLayerComponent>()->setTint(
              PhColor(0.5f, 0.7f, 1.0f, 0.9f));
        },
        3, hdr);
    EXPECT_EQ(CountingRenderer::meshes, 0);
  }
}

TEST_F(PhPathLayerRender, BlendsAsAMeshDoes) {
  for (const bool hdr : {false, true})
    for (const auto blend :
         {PhBlendMode2d::Additive, PhBlendMode2d::Multiply}) {
      SCOPED_TRACE(static_cast<int>(blend) * 10 + hdr);
      expectSame(
          [&](PhLayer &canvas) {
            star(*layer(canvas, -10, 0, 110, 110),
                 PhColor(0.6f, 0.5f, 0.9f, 1.0f));
            PhLayer *over = layer(canvas, 14, 6, 90, 90);
            over->setOpacity(0.7f);
            star(*over, PhColor(0.8f, 0.4f, 0.3f, 0.8f));
            over->getComponent<PhRendererLayerComponent>()->setBlendMode(blend);
          },
          3, hdr);
      EXPECT_EQ(CountingRenderer::meshes, 0);
    }
}

TEST_F(PhPathLayerRender, DrawsLinesAsAMeshDoes) {
  struct Case {
    const char *name;
    std::function<void(PhShapeLayerComponent &)> with;
  };
  const Case cases[] = {
      {"around", [](auto &) {}},
      {"thin", [](auto &shape) { shape.setLineWidth(1.0f); }},
      {"open", [](auto &shape) { shape.setClosed(false); }},
      {"curved",
       [](auto &shape) {
         shape.setInterpolation(PhSplineInterpolation::CatmullRom);
       }},
      {"dashes",
       [](auto &shape) {
         shape.setDash(12.0f);
         shape.setGap(9.0f);
         shape.setDashOffset(4.0f);
       }},
      {"part",
       [](auto &shape) {
         shape.setLineStart(0.7f);
         shape.setLineEnd(1.2f);
       }},
  };
  for (const Case &each : cases) {
    SCOPED_TRACE(each.name);
    expectSame(
        [&](PhLayer &canvas) {
          PhLayer *on = layer(canvas, 0, 0, 110, 80);
          on->setRotation(-12.0f);
          on->setScale({1.0f, 1.3f});
          auto *shape = star(*on, PhColor(0.2f, 0.5f, 0.9f, 1.0f));
          shape->setLineWidth(5.0f);
          shape->setLineColor(PhColor(1.0f, 0.9f, 0.3f, 1.0f));
          each.with(*shape);
        },
        20);
    EXPECT_EQ(CountingRenderer::meshes, 0);
  }
}

// Kinds, gradients, ends and corners, both ways.
TEST_F(PhPathLayerRender, DrawsAllKindsAsAMeshDoes) {
  using Shape = PhShapeLayerComponent;
  const auto gradient = [](Shape &shape, Shape::Fill how) {
    shape.setFill(how);
    shape.setFillGradient(
        PhGradient({{0.1f, PhColor(1.0f, 0.2f, 0.1f, 1.0f)},
                    {0.5f, PhColor(0.1f, 0.9f, 0.2f, 0.4f)},
                    {1.0f, PhColor(0.2f, 0.1f, 1.0f, 1.0f)}}));
  };
  struct Case {
    const char *name;
    std::function<void(Shape &)> with;
  };
  const Case cases[] = {
      {"round corners",
       [&](Shape &shape) {
         shape.setKind(Shape::Kind::Rectangle);
         shape.setCornerRadius(18.0f);
         gradient(shape, Shape::Fill::Linear);
         shape.setGradientEnd({0.8f, 0.1f});
       }},
      {"ellipse",
       [&](Shape &shape) {
         shape.setKind(Shape::Kind::Ellipse);
         gradient(shape, Shape::Fill::Radial);
       }},
      {"lit from one side",
       [&](Shape &shape) {
         shape.setKind(Shape::Kind::Ellipse);
         gradient(shape, Shape::Fill::Radial);
         shape.setGradientEnd({0.7f, 0.6f});
         shape.setGradientFocus({-0.5f, 0.4f});
         shape.setGradientAspect(1.6f);
         shape.setGradientSpread(Shape::Spread::Reflect);
         shape.setGradientOffset(0.6f);
       }},
      {"around",
       [&](Shape &shape) {
         shape.setKind(Shape::Kind::Ellipse);
         gradient(shape, Shape::Fill::Angular);
         shape.setGradientEnd({0.8f, 0.7f});
         shape.setGradientOffset(-1.3f);
       }},
      {"star",
       [&](Shape &shape) {
         shape.setKind(Shape::Kind::Star);
         shape.setCornerRadius(3.0f);
         shape.setLineJoin(Shape::Join::Round);
         shape.setLineWidth(7.0f);
       }},
      {"no fill",
       [&](Shape &shape) {
         shape.setKind(Shape::Kind::Polygon);
         shape.setFill(Shape::Fill::None);
         shape.setLineCap(Shape::Cap::Square);
         shape.setLineWidth(9.0f);
         shape.setDash(12.0f);
         shape.setGap(20.0f);
       }},
  };
  for (const bool hdr : {false, true})
    for (const Case &each : cases) {
      SCOPED_TRACE(each.name);
      SCOPED_TRACE(hdr);
      expectSame(
          [&](PhLayer &canvas) {
            PhLayer *on = layer(canvas, 4, 0, 110, 80);
            on->setRotation(17.0f);
            on->setOpacity(0.8f);
            auto *shape = star(*on, PhColor(0.2f, 0.5f, 0.9f, 1.0f));
            on->getComponent<PhRendererLayerComponent>()->setTint(
                PhColor(0.9f, 1.0f, 0.8f, 0.9f));
            each.with(*shape);
          },
          30, hdr);
      EXPECT_EQ(CountingRenderer::meshes, 0);
    }
}

// The gradient goes on where the edge fades out.
TEST_F(PhPathLayerRender, AGradientHasASoftEdgeToo) {
  using Shape = PhShapeLayerComponent;
  const auto draw = [&](float fade) {
    return picture([&](PhLayer &canvas) {
      auto *shape = star(*layer(canvas, 0, 0, 64, 64), kRed);
      shape->setKind(Shape::Kind::Rectangle);
      shape->setFill(Shape::Fill::Linear);
      shape->setFillGradient(PhGradient({{0.0f, kRed}, {1.0f, kGreen}}));
      shape->setFadeWidth(fade);
    });
  };
  const auto hard = draw(0.0f), soft = draw(0.25f);
  ASSERT_EQ(hard.size(), kSize * kSize);
  ASSERT_EQ(soft.size(), kSize * kSize);
  EXPECT_NEAR(at(hard, 34, 64).r, 1.0f, 0.06f);
  EXPECT_NEAR(at(hard, 94, 64).g, 1.0f, 0.06f);
  for (int x = 36; x < 92; ++x) {
    EXPECT_NEAR(at(hard, x, 64).r, at(soft, x, 64).r, 0.02f) << x;
    EXPECT_NEAR(at(hard, x, 64).g, at(soft, x, 64).g, 0.02f) << x;
  }
  EXPECT_NEAR(at(hard, 104, 64).g, 0.2f, 0.02f);
  EXPECT_GT(at(soft, 100, 64).g, 0.5f);
  EXPECT_LT(at(soft, 100, 64).r, 0.1f) << "held past its end";
  EXPECT_NEAR(at(soft, 120, 64).g, 0.2f, 0.02f);
}

// More fills and lines of one shape, under it and over it.
TEST_F(PhPathLayerRender, DrawsMorePartsAsAMeshDoes) {
  using Shape = PhShapeLayerComponent;
  const auto build = [&](PhLayer &canvas) {
    PhLayer *on = layer(canvas, 0, 0, 100, 80);
    auto *under = add<PhShapeLineLayerComponent>(*on);
    under->setLineWidth(20.0f);
    under->setLineColor(kGreen);
    under->setLineJoin(Shape::Join::Round);
    auto *shape = star(*on, kRed);
    shape->setKind(Shape::Kind::Rectangle);
    auto *fill = add<PhShapeFillLayerComponent>(*on);
    fill->setFill(Shape::Fill::Radial);
    fill->setFillGradient(
        PhGradient({{0.0f, PhColor(0.0f, 0.0f, 1.0f, 1.0f)},
                    {0.5f, PhColor(0.0f, 0.0f, 1.0f, 0.0f)}}));
    auto *line = add<PhShapeLineLayerComponent>(*on);
    line->setLineWidth(6.0f);
    line->setPaint(Shape::Fill::Linear);
    line->setLineGradient(PhGradient({{0.0f, kGreen}, {1.0f, kRed}}));
    line->setGradientStart({0.5f, 0.0f});
    line->setGradientEnd({0.5f, 1.0f});
  };
  for (const bool hdr : {false, true}) {
    SCOPED_TRACE(hdr);
    expectSame(build, 30, hdr);
    EXPECT_EQ(CountingRenderer::meshes, 0);
  }

  for (const bool meshes : {false, true}) {
    SCOPED_TRACE(meshes);
    asMeshes = meshes;
    const auto pixels = picture(build);
    ASSERT_EQ(pixels.size(), kSize * kSize);
    EXPECT_NEAR(at(pixels, 64, 64).b, 1.0f, 0.05f) << "over the shape";
    EXPECT_NEAR(at(pixels, 24, 64).r, 1.0f, 0.02f) << "the shape itself";
    EXPECT_NEAR(at(pixels, 7, 64).g, 1.0f, 0.02f) << "under it, and wider";
    // The line, from its bottom to its top.
    EXPECT_GT(at(pixels, 64, 104).g, 0.9f);
    EXPECT_GT(at(pixels, 64, 24).r, 0.9f);
  }
  asMeshes = false;
}

// All of a shape again, and the next one over all of that.
TEST_F(PhPathLayerRender, DrawsCopiesAsMeshesDo) {
  using Shape = PhShapeLayerComponent;
  const auto build = [&](PhLayer &canvas) {
    PhLayer *on = layer(canvas, -30, 0, 40, 40);
    auto *shape = star(*on, kRed);
    shape->setKind(Shape::Kind::Rectangle);
    shape->setLineWidth(6.0f);
    shape->setLineColor(kGreen);
    auto *repeater = add<PhShapeRepeaterLayerComponent>(*on);
    repeater->setMove({30.0f, 0.0f});
    repeater->setScale({1.0f, 1.5f});
    repeater->setEndOpacity(0.5f);
  };
  for (const bool hdr : {false, true}) {
    SCOPED_TRACE(hdr);
    expectSame(build, 30, hdr);
    EXPECT_EQ(CountingRenderer::meshes, 0);
  }
  for (const bool meshes : {false, true}) {
    SCOPED_TRACE(meshes);
    asMeshes = meshes;
    const auto pixels = picture(build);
    ASSERT_EQ(pixels.size(), kSize * kSize);
    // Their middles are at 34, 64 and 94.
    EXPECT_NEAR(at(pixels, 34, 64).r, 1.0f, 0.02f);
    EXPECT_NEAR(at(pixels, 44, 64).g, 0.75f, 0.08f) << "the next one's line";
    EXPECT_NEAR(at(pixels, 64, 64).r, 0.75f, 0.03f) << "half as much of it";
    EXPECT_NEAR(at(pixels, 100, 64).r, 0.55f, 0.03f) << "and of the last";
    // Which is the highest of them.
    EXPECT_GT(at(pixels, 100, 100).r, 0.5f);
    EXPECT_NEAR(at(pixels, 34, 100).r, 0.1f, 0.02f);
  }
  asMeshes = false;
}

// A soft edge is a picture, which there is only one of.
TEST_F(PhPathLayerRender, CopiesHaveTheSoftEdgeToo) {
  const auto build = [&](PhLayer &canvas) {
    PhLayer *on = layer(canvas, -30, 0, 40, 40);
    auto *shape = star(*on, kRed);
    shape->setKind(PhShapeLayerComponent::Kind::Ellipse);
    shape->setFadeWidth(0.2f);
    add<PhShapeRepeaterLayerComponent>(*on)->setMove({60.0f, 0.0f});
  };
  const auto pixels = picture(build);
  ASSERT_EQ(pixels.size(), kSize * kSize);
  for (const int y : {64, 80, 86})
    for (const int x : {34, 24})
      EXPECT_NEAR(at(pixels, x, y).r, at(pixels, x + 60, y).r, 0.02f)
          << x << ", " << y;
  EXPECT_GT(at(pixels, 94, 64).r, 0.95f);
}
// Another fill of a soft shape is as soft.
TEST_F(PhPathLayerRender, MorePartsHaveTheSoftEdgeToo) {
  using Shape = PhShapeLayerComponent;
  const auto draw = [&](bool more) {
    return picture([&](PhLayer &canvas) {
      PhLayer *on = layer(canvas, 0, 0, 64, 64);
      auto *shape = star(*on, kRed);
      shape->setKind(Shape::Kind::Ellipse);
      shape->setFadeWidth(0.25f);
      if (!more)
        return;
      shape->setFill(Shape::Fill::None);
      auto *fill = add<PhShapeFillLayerComponent>(*on);
      fill->setFill(Shape::Fill::Solid);
      fill->setFillColor(kRed);
    });
  };
  const auto own = draw(false), more = draw(true);
  ASSERT_EQ(own.size(), kSize * kSize);
  ASSERT_EQ(more.size(), kSize * kSize);
  EXPECT_GT(at(own, 100, 64).r, 0.3f) << "nothing to compare";
  for (size_t i = 0; i < own.size(); ++i) {
    ASSERT_NEAR(own[i].r, more[i].r, kNear) << i;
    ASSERT_NEAR(own[i].g, more[i].g, kNear) << i;
  }
}

// What crosses itself is one line, and no darker there.
TEST_F(PhPathLayerRender, ALineIsAsOpaqueWhereItCrossesItself) {
  const auto pixels = picture([&](PhLayer &canvas) {
    auto *shape =
        star(*layer(canvas, 0, 0, 120, 120), PhColor(0.0f, 0.0f, 0.0f, 0.0f));
    shape->setLineWidth(8.0f);
    shape->setLineColor(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
  });
  ASSERT_EQ(pixels.size(), kSize * kSize);
  for (const PhColor &pixel : pixels)
    ASSERT_LE(pixel.r, 0.55f + kNear);
}

// Soft edges are still those of the distance field.
TEST_F(PhPathLayerRender, ASoftEdgeIsNoPath) {
  expectSame([&](PhLayer &canvas) {
    star(*layer(canvas, 0, 0, 100, 100), kRed)->setFadeWidth(0.1f);
    star(*layer(canvas, 20, 0, 60, 60), kGreen);
  });
  EXPECT_EQ(CountingRenderer::meshes, 1);
}

// Pictures between them stay between them, however they take turns.
TEST_F(PhPathLayerRender, KeepsTheOrderOfTheLayers) {
  for (const bool hdr : {false, true}) {
    SCOPED_TRACE(hdr);
    expectSame(
        [&](PhLayer &canvas) {
          for (int i = 0; i < 9; ++i) {
            const float x = static_cast<float>(i) * 9.0f - 36.0f;
            const float part = static_cast<float>(i) / 9.0f;
            const PhColor color(1.0f - part, part, 0.5f, 0.9f);
            if (i % 3 == 1)
              rect(canvas, x, 0, 20, 90, color);
            else
              star(*layer(canvas, x, 0, 70, 70), color);
          }
        },
        3, hdr);
    EXPECT_EQ(CountingRenderer::meshes, 0);
  }
}

// Whatever else is between them: faded and added pictures, soft edges, and a
// shape that is a mesh by then.
TEST_F(PhPathLayerRender, TakesTurnsWithAllThatIsNoPath) {
  for (const bool hdr : {false, true}) {
    SCOPED_TRACE(hdr);
    expectSame(
        [&](PhLayer &canvas) {
          star(*layer(canvas, -20, 10, 90, 90), kRed);
          rect(canvas, 0, 20, 110, 24, PhColor(0.2f, 0.9f, 0.4f, 0.6f))
              ->getComponent<PhRendererLayerComponent>()
              ->setBlendMode(PhBlendMode2d::Additive);
          star(*layer(canvas, 20, -10, 80, 80), PhColor(0.3f, 0.4f, 1.0f, 0.8f))
              ->setLineWidth(3.0f);
          star(*layer(canvas, 0, 0, 70, 70), kGreen)->setFadeWidth(0.1f);
          star(*layer(canvas, -10, -20, 60, 80),
               PhColor(0.9f, 0.9f, 0.1f, 0.5f));
          PhLayer *mesh = layer(canvas, 25, 25, 50, 50);
          auto *shape = add<PhShapeLayerComponent>(*mesh);
          shape->setKind(PhShapeLayerComponent::Kind::Star);
          shape->setFillColor(PhColor(0.9f, 0.2f, 0.8f, 1.0f));
          add<MeshRenderer>(*mesh);
          rect(canvas, -30, -30, 40, 40, PhColor(0.5f, 0.6f, 0.7f, 1.0f))
              ->getComponent<PhRendererLayerComponent>()
              ->setBlendMode(PhBlendMode2d::Multiply);
          star(*layer(canvas, 10, 20, 100, 40),
               PhColor(1.0f, 0.5f, 0.0f, 0.7f));
        },
        8, hdr);
    EXPECT_EQ(CountingRenderer::meshes, 1) << "the soft one";
  }
}

// One that says nothing of a stencil is not drawn where there is one.
TEST_F(PhPathLayerRender, OthersHaveAPassWithoutAStencil) {
  struct Other : PhLayerComponent {
    int drawn = 0, withStencil = 0;
    bool draws2d() const override { return true; }
    void render2d(PhGpuCommandBuffer &commands, const PhMatrix4f &,
                  PhGpuTextureFormat) override {
      ++drawn;
      withStencil +=
          commands.depthStencilFormat() != PhGpuTextureFormat::Unknown;
    }
  };
  std::shared_ptr<Other> kept; // longer than the scene
  const auto pixels = picture([&](PhLayer &canvas) {
    star(*layer(canvas, 0, 0, 100, 100), kRed);
    kept = std::make_shared<Other>();
    layer(canvas, 0, 0, 10, 10)->addComponent(kept);
    star(*layer(canvas, 20, 0, 60, 60), kGreen);
  });
  ASSERT_EQ(pixels.size(), kSize * kSize);
  EXPECT_EQ(kept->drawn, 1);
  EXPECT_EQ(kept->withStencil, 0);
  EXPECT_NEAR(at(pixels, 84, 64).g, 1.0f, 0.02f);
}

// What is beside a renderer comes and goes.
TEST_F(PhPathLayerRender, DrawsWhatIsBesideItByNow) {
  PhSceneComposite scene;
  PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
  canvas->setSize({kSize, kSize});
  auto *shown = add<PhCanvasLayerComponent>(*canvas);
  shown->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  PhLayer *on = layer(*canvas, 0, 0, 100, 100);
  auto *renderer = add<PhRendererLayerComponent>(*on);
  renderer->setTint(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  scene.load();
  double now = 0.0;
  // The colours of the middle and of a corner of the layer.
  const auto look = [&] {
    scene.advanceContent(now += 0.02);
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    const auto texture = shown->renderToTexture(width, height);
    auto commands = PhEngine::instance()
                        .getSubsystem<PhGpuServer>()
                        .device()
                        ->acquireCommandBuffer();
    std::vector<uint8_t> bytes(4 * kSize * kSize);
    EXPECT_TRUE(texture && commands &&
                phDownload8Bits(*commands, *texture, bytes.data()));
    std::string colors;
    for (const int place : {64, 17}) {
      const uint8_t *p = &bytes[static_cast<size_t>(place * kSize + place) * 4];
      colors += p[0] > 200 && p[1] > 200 ? "white "
                : p[0] > 200             ? "red "
                : p[1] > 200             ? "green "
                                         : "none ";
    }
    return colors;
  };
  auto image = std::make_shared<PhImage>(4, 4, PhImage::Format::RGBA8);
  image->fill(0, 255, 0, 255);
  const auto green = std::make_shared<PhImageTextureResource>();
  green->setImage(image);
  EXPECT_EQ(look(), "white white ");
  // Each may be where the last one was.
  for (int i = 0; i < 10; ++i) {
    SCOPED_TRACE(i);
    auto *shape = add<PhShapeLayerComponent>(*on);
    shape->setKind(PhShapeLayerComponent::Kind::Ellipse);
    shape->setFillColor(kRed);
    EXPECT_EQ(look(), "red none ");
    shape->setEnabled(false);
    EXPECT_EQ(look(), "white white ");
    shape->setEnabled(true);
    EXPECT_EQ(look(), "red none ");
    on->removeComponent(shape);
    EXPECT_EQ(look(), "white white ");
    auto *sprite = add<PhSpriteLayerComponent>(*on);
    sprite->setTexture(PhRef<PhTextureResource>(green));
    EXPECT_EQ(look(), "green green ");
    on->removeComponent(sprite);
    if (i % 2) {
      EXPECT_EQ(look(), "white white ");
    }
  }
}
// In groups, which are drawn apart, and under blends that read what is there.
TEST_F(PhPathLayerRender, WorksInAndUnderGroups) {
  using Blend = PhGroupLayerComponent::BlendMode;
  for (const bool hdr : {false, true}) {
    SCOPED_TRACE(hdr);
    expectSame(
        [&](PhLayer &canvas) {
          star(*layer(canvas, -20, 0, 100, 100), kRed);
          PhLayer *group = layer(canvas, 0, 0, kSize, kSize);
          group->setOpacity(0.6f);
          add<PhGroupLayerComponent>(*group)->setBlendMode(Blend::Overlay);
          star(*layer(*group, 10, 10, 80, 80), kGreen);
          rect(*group, 20, 0, 30, 60, PhColor(0.3f, 0.3f, 0.9f, 1.0f));
          PhLayer *inner = star(*layer(*group, 0, -20, 70, 70), kRed)->layer();
          add<PhBlurLayerComponent>(*inner)->setRadius(4.0f);
          star(*layer(canvas, 30, 30, 60, 60), PhColor(0.9f, 0.9f, 0.2f, 0.7f));
          PhLayer *last = layer(canvas, -30, -30, 60, 60);
          star(*last, kGreen);
          add<PhGroupLayerComponent>(*last)->setBlendMode(Blend::Difference);
        },
        3, hdr);
    EXPECT_EQ(CountingRenderer::meshes, 0);
  }
}

// It is drawn again, and as it is by then.
TEST_F(PhPathLayerRender, FollowsWhatChanges) {
  PhShapeLayerComponent *shape = nullptr;
  const auto all = [&](PhLayer &in) {
    shape = star(*layer(in, 0, 0, 100, 100), kRed);
    PhVectorShape2d outline;
    outline.setPoints({{0, 0}, {1, 0}, {1, 1}, {0, 1}});
    shape->setVectorShape(outline);
  };
  auto pixels = picture(all);
  ASSERT_EQ(pixels.size(), kSize * kSize);
  EXPECT_NEAR(at(pixels, 64, 64).r, 1.0f, kNear);
  EXPECT_NEAR(at(pixels, 5, 64).r, 0.1f, kNear);
  pixels = picture([&](PhLayer &in) {
    all(in);
    shape->onUpdateContent(); // and changed after that
    PhVectorShape2d half;
    half.setPoints({{0, 0}, {0.5f, 0}, {0.5f, 1}, {0, 1}});
    shape->setVectorShape(half);
    shape->setLineWidth(4.0f);
    shape->setLineColor(kGreen);
  });
  ASSERT_EQ(pixels.size(), kSize * kSize);
  EXPECT_NEAR(at(pixels, 40, 64).r, 1.0f, kNear);
  EXPECT_NEAR(at(pixels, 64, 64).g, 1.0f, kNear);
  EXPECT_NEAR(at(pixels, 90, 64).r, 0.1f, kNear);
}

// One that stays as it is becomes a mesh, and looks the same; one that changes
// is a path again.
TEST_F(PhPathLayerRender, IsAMeshOnceItsOutlineStays) {
  PhSceneComposite scene;
  PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
  canvas->setSize({kSize, kSize});
  auto *shown = add<PhCanvasLayerComponent>(*canvas);
  PhLayer *on = layer(*canvas, 0, 0, 100, 100);
  auto *shape = star(*on, kRed);
  shape->setLineWidth(4.0f);
  scene.load();
  double now = 0.0;
  // How many of so many frames were drawn as a mesh.
  const auto run = [&](int frames, const std::function<void(int)> &change) {
    CountingRenderer::meshes = 0;
    for (int i = 0; i < frames; ++i) {
      change(i);
      scene.advanceContent(now += 0.02);
      scene.beginRenderEpoch();
      int width = 0, height = 0;
      EXPECT_NE(shown->renderToTexture(width, height), nullptr);
    }
    return CountingRenderer::meshes;
  };
  EXPECT_EQ(run(5, [](int) {}), 0);
  run(80, [](int) {});
  EXPECT_EQ(run(5, [](int) {}), 5);
  // Where it is, and what it is painted in, is no other outline.
  EXPECT_EQ(run(5,
                [&](int i) {
                  on->setPosition({static_cast<float>(i), 0.0f});
                  on->setRotation(static_cast<float>(i));
                  on->setOpacity(0.5f);
                  shape->setFillColor(kGreen);
                }),
            5);
  EXPECT_EQ(run(90,
                [&](int i) {
                  if (i % 4 == 0)
                    shape->setLineEnd(0.99f - static_cast<float>(i) * 0.01f);
                }),
            0);
}
