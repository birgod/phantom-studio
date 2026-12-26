#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "render/PhShapeOutlines2d.hpp"
#include "scene/PhSceneNodeArchive.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhPathEditLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"
#include "serialization/PhReflectionArchive.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Kind = PhShapeLayerComponent::Kind;
using Fill = PhShapeLayerComponent::Fill;
using Cap = PhShapeLayerComponent::Cap;
using Join = PhShapeLayerComponent::Join;
constexpr float kPi = std::numbers::pi_v<float>;

void expectNear(const PhVector2f &a, const PhVector2f &b, float eps = 1e-3f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

// What it encloses, less than 0 where it goes round clockwise (Y up).
float areaOf(const PhVectorPath &path) {
  float area = 0.0f;
  for (const auto &line : path.lines(PhVectorTransforms::kIdentity, 0.001f)) {
    EXPECT_TRUE(line.closed);
    for (size_t i = 0; i < line.points.size(); ++i) {
      const PhVector2f &a = line.points[i],
                       &b = line.points[(i + 1) % line.points.size()];
      area += (a.x() * b.y() - a.y() * b.x()) * 0.5f;
    }
  }
  return area;
}

struct Fixture {
  PhLayer layer{"Shape"};
  std::shared_ptr<PhShapeLayerComponent> shape =
      std::make_shared<PhShapeLayerComponent>();

  Fixture() {
    layer.setSize({200.0f, 100.0f});
    layer.addComponent(shape);
  }
  // In pixels of the layer.
  float covered(const PhShape2d *of) const {
    if (!of)
      return 0.0f;
    const size_t stride = of->layout == PhVertexLayout2d::PosUV ? 4 : 3;
    const auto at = [&](size_t i) {
      const size_t v = of->indices[i] * stride;
      return PhVector2f(of->vertices[v] * layer.size().x(),
                        of->vertices[v + 1] * layer.size().y());
    };
    float sum = 0.0f;
    for (size_t i = 0; i + 2 < of->indices.size(); i += 3) {
      const PhVector2f a = at(i), u(at(i + 1) - a), v(at(i + 2) - a);
      sum += std::abs(u.x() * v.y() - u.y() * v.x()) * 0.5f;
    }
    return sum;
  }
  float filled() {
    shape->onUpdateContent();
    return covered(shape->shape());
  }
  float lined() {
    shape->onUpdateContent();
    const auto lines = shape->overlays();
    return lines.empty() ? 0.0f : covered(lines.front().shape);
  }
};

} // namespace

// ── The plain outlines ───────────────────────────────────────────────────────

TEST(PhShapeOutlines2dTest, GoRoundClockwiseFromTheTop) {
  const PhVector2f size(200.0f, 100.0f);
  const auto rectangle = PhShapeOutlines2d::rectangle(size, 0.0f);
  EXPECT_EQ(rectangle.points.size(), 4u);
  expectNear(rectangle.points[0], {0.0f, 100.0f});
  expectNear(rectangle.points[1], {200.0f, 100.0f});
  EXPECT_NEAR(areaOf(rectangle), -20000.0f, 0.1f);

  const auto ellipse = PhShapeOutlines2d::ellipse(size);
  expectNear(ellipse.points.front(), {100.0f, 100.0f});
  EXPECT_NEAR(areaOf(ellipse), -kPi * 100.0f * 50.0f, 5.0f);

  const auto triangle = PhShapeOutlines2d::polygon(size, 3, 0.0f);
  ASSERT_EQ(triangle.points.size(), 3u);
  expectNear(triangle.points[0], {100.0f, 100.0f});
  expectNear(triangle.points[1],
             {100.0f + 100.0f * std::sin(kPi / 1.5f), 25.0f});

  const auto star = PhShapeOutlines2d::star(size, 5, 0.5f, 0.0f);
  ASSERT_EQ(star.points.size(), 10u);
  expectNear(star.points[5], {100.0f, 25.0f});
}

TEST(PhShapeOutlines2dTest, RoundsCornersAsFarAsThereIsRoom) {
  const PhVector2f size(200.0f, 100.0f);
  const float corner = (4.0f - kPi); // of a square around a circle, what is cut
  EXPECT_NEAR(areaOf(PhShapeOutlines2d::rectangle(size, 20.0f)),
              -(20000.0f - corner * 400.0f), 1.0f);
  // Half a circle at each end, and no more than that.
  for (const float radius : {50.0f, 80.0f, 1e6f})
    EXPECT_NEAR(areaOf(PhShapeOutlines2d::rectangle(size, radius)),
                -(20000.0f - corner * 2500.0f), 3.0f)
        << radius;

  // Sharp corners and those that turn in: as far from the middle of their
  // circle everywhere, and touching both sides.
  const auto star = PhShapeOutlines2d::star({200.0f, 200.0f}, 5, 0.4f, 6.0f);
  int curves = 0;
  size_t next = 0;
  for (const auto step : star.steps) {
    if (step == PhVectorPath::Step::Close)
      break;
    if (step == PhVectorPath::Step::Cubic) {
      ++curves;
      const PhVector2f from = star.points[next - 1];
      const PhVector2f out(star.points[next] - from);
      const PhVector2f way(star.points[next + 2] - from);
      const float side = out.x() * way.y() - out.y() * way.x() > 0 ? 6.f : -6.f;
      const PhVector2f middle(from + PhVector2f(-out.y(), out.x()) *
                                         (side / out.norm()));
      PhVectorPath one;
      one.moveTo(from).cubicTo(star.points[next], star.points[next + 1],
                               star.points[next + 2]);
      const auto lines = one.lines(PhVectorTransforms::kIdentity, 0.01f);
      for (const PhVector2f &on : lines.front().points)
        EXPECT_NEAR((on - middle).norm(), 6.0f, 0.01f);
      next += 3;
    } else {
      ++next;
    }
  }
  EXPECT_GE(curves, 10);
  EXPECT_TRUE(PhShapeOutlines2d::rounded({}, 1.0f).steps.empty());
}

TEST(PhShapeOutlines2dTest, CornersThatAreNoneAreLeftAsTheyAre) {
  // Twice the same place, straight on, and back the way it came.
  const PhVector2f corners[] = {{0, 0},  {0, 0},   {5, 0},
                                {10, 0}, {10, 10}, {10, 4}};
  for (const PhVector2f &point :
       PhShapeOutlines2d::rounded(corners, 3.0f).points) {
    EXPECT_TRUE(std::isfinite(point.x()) && std::isfinite(point.y()));
    EXPECT_LE(point.norm(), 15.0f);
  }
}

// ── The layer ────────────────────────────────────────────────────────────────

TEST(PhShapeLayerTest, FillsWhatItsKindIs) {
  Fixture all;
  EXPECT_NEAR(all.filled(), 20000.0f, 1.0f);
  all.shape->setCornerRadius(20.0f);
  const float corners = 20000.0f - (4.0f - kPi) * 400.0f;
  EXPECT_NEAR(all.filled(), corners, 10.0f);
  // As round however the layer is stretched.
  all.layer.setSize({400.0f, 100.0f});
  EXPECT_NEAR(all.filled(), corners + 20000.0f, 10.0f);
  all.shape->setKind(Kind::Ellipse);
  EXPECT_NEAR(all.filled(), kPi * 200.0f * 50.0f, 30.0f);
  all.shape->setCornerRadius(0.0f);
  all.shape->setKind(Kind::Polygon);
  all.shape->setPoints(4);
  EXPECT_NEAR(all.filled(), 20000.0f, 1.0f);
  all.shape->setKind(Kind::Star);
  all.shape->setInnerRadius(0.0f);
  EXPECT_NEAR(all.filled(), 0.0f, 1.0f);

  // No numbers, or none that make sense.
  all.shape->setCornerRadius(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FLOAT_EQ(all.shape->cornerRadius(), 0.0f);
  all.shape->setPoints(-4);
  EXPECT_EQ(all.shape->points(), 3);
  all.shape->setInnerRadius(7.0f);
  EXPECT_FLOAT_EQ(all.shape->innerRadius(), 1.0f);
}

TEST(PhShapeLayerTest, FillsWithNothingAColourOrAGradient) {
  Fixture all;
  const auto &material =
      dynamic_cast<const PhVectorShapeMaterial2d &>(*all.shape->material());
  EXPECT_FALSE(material.hasGradient());
  all.shape->setLineWidth(4.0f);
  all.shape->setFill(Fill::None);
  EXPECT_FLOAT_EQ(all.filled(), 0.0f);
  EXPECT_GT(all.lined(), 100.0f) << "the line stays";

  all.shape->setFill(Fill::Linear);
  EXPECT_NEAR(all.filled(), 20000.0f, 1.0f);
  EXPECT_EQ(all.shape->shape()->layout, PhVertexLayout2d::PosUV);
  ASSERT_TRUE(material.hasGradient());
  const auto along = [&](float x, float y) {
    return material.paint.gradientAt({x, y});
  };
  EXPECT_NEAR(along(0.0f, 0.3f).x(), 0.0f, 1e-4f);
  EXPECT_NEAR(along(1.0f, 0.9f).x(), 1.0f, 1e-4f);
  // Across it in pixels, not in the layer's (0, 0)-(1, 1).
  all.shape->setGradientStart({0.0f, 0.0f});
  all.shape->setGradientEnd({1.0f, 1.0f});
  all.filled();
  EXPECT_NEAR(along(1.0f, 0.0f).x(), 0.8f, 1e-4f);

  // A circle, however the layer is stretched.
  all.shape->setGradientStart({0.0f, 0.5f});
  all.shape->setGradientEnd({1.0f, 0.5f});
  all.shape->setFill(Fill::Radial);
  EXPECT_FLOAT_EQ(all.shape->gradientStart().x(), 0.5f) << "from the middle";
  all.filled();
  EXPECT_NEAR(along(0.5f, 0.5f).norm(), 0.0f, 1e-4f);
  EXPECT_NEAR(along(1.0f, 0.5f).norm(), 1.0f, 1e-4f);
  EXPECT_NEAR(along(0.5f, 1.0f).norm(), 0.5f, 1e-4f);
  all.layer.setSize({100.0f, 100.0f});
  all.filled();
  EXPECT_NEAR(along(0.5f, 1.0f).norm(), 1.0f, 1e-4f);
}

TEST(PhShapeLayerTest, ARoundGradientStartsAndReachesWhereItIsAskedTo) {
  Fixture all; // 200 x 100
  const auto &paint =
      dynamic_cast<const PhVectorShapeMaterial2d &>(*all.shape->material())
          .paint;
  const auto along = [&](float x, float y) {
    all.filled();
    return paint.alongAt(paint.gradientAt({x, y}));
  };
  all.shape->setFill(Fill::Radial);
  EXPECT_TRUE(all.shape->isGradientRound());
  EXPECT_TRUE(all.shape->hasGradientEnds());
  // To the right the way to its end, and to the left of that.
  all.shape->setGradientFocus({0.5f, 0.0f});
  EXPECT_NEAR(along(0.75f, 0.5f), 0.0f, 1e-4f);
  all.shape->setGradientFocus({0.0f, 0.4f});
  EXPECT_NEAR(along(0.5f, 0.9f), 0.0f, 1e-3f);
  all.shape->setGradientEnd({0.5f, 0.0f});
  EXPECT_NEAR(along(0.6f, 0.5f), 0.0f, 1e-3f) << "it turns with its end";
  all.shape->setGradientFocus({0.0f, NAN});
  EXPECT_FLOAT_EQ(all.shape->gradientFocus().y(), 0.4f);
  all.shape->setGradientFocus({0.0f, 0.0f});

  all.shape->setGradientEnd({1.0f, 0.5f});
  all.shape->setGradientAspect(0.5f);
  EXPECT_NEAR(along(1.0f, 0.5f), 1.0f, 1e-4f);
  EXPECT_NEAR(along(0.5f, 1.0f), 1.0f, 1e-4f) << "as an ellipse";
  all.shape->setGradientAspect(-1.0f);
  EXPECT_GT(all.shape->gradientAspect(), 0.0f);

  all.shape->setGradientSpread(PhShapeLayerComponent::Spread::Repeat);
  all.filled();
  EXPECT_EQ(paint.spread, PhVectorPaint::Spread::Repeat);
  // A linear one has no sides.
  all.shape->setFill(Fill::Linear);
  EXPECT_FALSE(all.shape->isGradientRound());
  EXPECT_NEAR(along(0.25f, 0.9f), 0.25f, 1e-4f);
}

TEST(PhShapeLayerTest, AnAngularGradientGoesAsAClock) {
  Fixture all;
  all.layer.setSize({100.0f, 100.0f});
  all.shape->setFill(Fill::Angular);
  EXPECT_TRUE(all.shape->hasGradient());
  EXPECT_FALSE(all.shape->hasGradientEnds());
  all.filled();
  const auto &paint =
      dynamic_cast<const PhVectorShapeMaterial2d &>(*all.shape->material())
          .paint;
  const auto along = [&](float x, float y) {
    return paint.alongAt(paint.gradientAt({x, y}));
  };
  EXPECT_NEAR(along(0.5001f, 0.9f), 0.0f, 1e-3f) << "from the top on";
  EXPECT_NEAR(along(0.9f, 0.5f), 0.25f, 1e-4f);
  EXPECT_NEAR(along(0.5f, 0.1f), 0.5f, 1e-4f);
  EXPECT_NEAR(along(0.1f, 0.5f), 0.75f, 1e-4f);
}

TEST(PhShapeLayerTest, DrawsItsLineWithTheEndsAndCornersAskedFor) {
  Fixture all;
  auto &shape = *all.shape;
  shape.setFill(Fill::None);
  shape.setLineWidth(10.0f);
  // 600 around, and the outer corners.
  EXPECT_NEAR(all.lined(), 6000.0f, 1.0f);
  shape.setLineJoin(Join::Bevel);
  EXPECT_NEAR(all.lined(), 6000.0f - 4.0f * 12.5f, 1.0f);
  shape.setLineJoin(Join::Round);
  EXPECT_NEAR(all.lined(), 6000.0f - 4.0f * 25.0f * (1.0f - kPi / 4.0f), 2.0f);
  shape.setLineJoin(Join::Miter);
  shape.setMiterLimit(1.2f);
  EXPECT_NEAR(all.lined(), 6000.0f - 4.0f * 12.5f, 1.0f);

  // Along the upper side, 100 of 200 pixels.
  shape.setLineStart(50.0f / 600.0f);
  shape.setLineEnd(150.0f / 600.0f);
  const float half = kPi * 25.0f; // of a circle at both ends
  EXPECT_NEAR(all.lined(), 1000.0f + half, 2.0f);
  shape.setLineCap(Cap::Flat);
  EXPECT_NEAR(all.lined(), 1000.0f, 1.0f);
  shape.setLineCap(Cap::Square);
  EXPECT_NEAR(all.lined(), 1100.0f, 1.0f);
  // Dashes are flat unless something else is asked for.
  shape.setDash(20.0f);
  shape.setGap(30.0f);
  shape.setLineCap(Cap::Auto);
  EXPECT_NEAR(all.lined(), 400.0f, 1.0f);
  shape.setLineCap(Cap::Round);
  EXPECT_NEAR(all.lined(), 400.0f + 2.0f * half, 4.0f);
}

TEST(PhShapeLayerTest, BecomesThePathOfWhatItWas) {
  Fixture all;
  auto &shape = *all.shape;
  shape.setCornerRadius(20.0f);
  const float before = all.filled();
  shape.setKind(Kind::Path);
  EXPECT_EQ(shape.vectorShape().pointCount(), 8u);
  EXPECT_EQ(shape.interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_NEAR(all.filled(), before, 5.0f);

  // Not touched yet: it is the next one's.
  shape.setKind(Kind::Ellipse);
  shape.setKind(Kind::Path);
  EXPECT_EQ(shape.vectorShape().pointCount(), 4u);
  EXPECT_NEAR(all.filled(), kPi * 5000.0f, 15.0f);
  shape.setCornerRadius(0.0f);
  shape.setKind(Kind::Star);
  shape.setKind(Kind::Path);
  EXPECT_EQ(shape.interpolation(), PhSplineInterpolation::Linear);
  EXPECT_EQ(shape.vectorShape().pointCount(), 10u);

  // One that was drawn is kept.
  auto drawn = shape.vectorShape();
  drawn.setPoints({{0, 0}, {1, 0}, {0, 1}});
  shape.setVectorShape(drawn);
  shape.setKind(Kind::Rectangle);
  EXPECT_NEAR(all.filled(), 20000.0f, 1.0f);
  shape.setKind(Kind::Path);
  EXPECT_EQ(shape.vectorShape().pointCount(), 3u);
  EXPECT_NEAR(all.filled(), 10000.0f, 1.0f);
}

TEST(PhShapeLayerTest, OnlyAPathHasPointsToEdit) {
  Fixture all;
  auto editor = std::make_shared<PhPathEditLayerComponent>();
  all.layer.addComponent(editor);
  EXPECT_FALSE(editor->hasTarget());
  all.shape->setKind(Kind::Path);
  EXPECT_TRUE(editor->hasTarget());
}

TEST(PhShapeLayerTest, IsAsLargeAsWhatItIsFor) {
  PhLayer canvas("Canvas");
  canvas.setSize({1000.0f, 500.0f});
  canvas.addComponent(std::make_shared<PhCanvasLayerComponent>());
  PhLayer *plain = canvas.createChild("Plain");
  plain->addComponent(std::make_shared<PhShapeLayerComponent>());
  expectNear(plain->size(), {200.0f, 200.0f});
  PhLayer *path = canvas.createChild("Path");
  auto drawn = std::make_shared<PhShapeLayerComponent>();
  drawn->setKind(Kind::Path);
  path->addComponent(drawn);
  expectNear(path->size(), {1000.0f, 500.0f});
}

// ── Its former name ──────────────────────────────────────────────────────────

namespace {

// As scenes were saved while it was called Vector Shape.
constexpr const char *kOldLayer = R"({
  "__type": "Layer", "name": "Mask", "size": {"x": 300.0, "y": 200.0},
  "components": [
    {"__type": "RendererLayerComponent"},
    {"__type": "VectorShapeLayerComponent",
     "fillColor": {"r": 0.25, "g": 0.5, "b": 0.75, "a": 1.0},
     "lineWidth": 6.0,
     "lineColor": {"r": 1.0, "g": 0.0, "b": 0.0, "a": 1.0},
     "dash": 5.0,
     "vectorShape": {
       "interpolation": "CatmullRom", "closed": true, "fadeWidth": 0.125,
       "fadeGamma": 2.0, "tessellation": 16,
       "knots": [
         {"__type": "SplineKnot2f", "position": {"x": 0.0, "y": 0.0}},
         {"__type": "SplineKnot2f", "position": {"x": 1.0, "y": 0.0}},
         {"__type": "SplineKnot2f", "position": {"x": 0.5, "y": 1.0}}]}}],
  "children": []})";

std::unique_ptr<PhSceneNode> made(const PhArchive &archive) {
  return PhSceneNodeArchive::instantiateNode(
      archive, [] { return std::make_unique<PhLayer>(); });
}

} // namespace

TEST(PhShapeLayerTest, AVectorShapeOfAnOldSceneIsAPath) {
  bool ok = false;
  const PhArchive old =
      PhArchive::parse(kOldLayer, PhArchive::Format::JSON, &ok);
  ASSERT_TRUE(ok);
  const auto node = made(old);
  ASSERT_NE(node, nullptr);
  auto *shape =
      static_cast<PhLayer *>(node.get())->getComponent<PhShapeLayerComponent>();
  ASSERT_NE(shape, nullptr);
  EXPECT_TRUE(node->absentComponents().empty());
  EXPECT_EQ(shape->kind(), Kind::Path);
  EXPECT_FLOAT_EQ(shape->miterLimit(), 2.0f) << "its corners were cut sooner";
  EXPECT_EQ(shape->fill(), Fill::Solid);
  EXPECT_FLOAT_EQ(shape->fillColor().b, 0.75f);
  EXPECT_FLOAT_EQ(shape->lineWidth(), 6.0f);
  EXPECT_FLOAT_EQ(shape->dash(), 5.0f);
  EXPECT_FLOAT_EQ(shape->fadeWidth(), 0.125f);
  EXPECT_EQ(shape->interpolation(), PhSplineInterpolation::CatmullRom);
  ASSERT_EQ(shape->vectorShape().pointCount(), 3u);
  expectNear(shape->vectorShape().point(2), {0.5f, 1.0f});

  // Saved again it has its new name, and what the old one stood for.
  shape->setMiterLimit(3.0f);
  const PhArchive now =
      PhSceneNodeArchive::saveNode(*node, PhSceneNodeArchive::resolver());
  EXPECT_EQ(now.dump(PhArchive::Format::JSON).find("VectorShapeLayer"),
            std::string::npos);
  const auto again = made(now);
  ASSERT_NE(again, nullptr);
  shape = static_cast<PhLayer *>(again.get())
              ->getComponent<PhShapeLayerComponent>();
  ASSERT_NE(shape, nullptr);
  EXPECT_EQ(shape->kind(), Kind::Path);
  EXPECT_FLOAT_EQ(shape->miterLimit(), 3.0f);
}

TEST(PhShapeLayerTest, ItsFormerNameStillFindsAndMakesIt) {
  auto *type = PhTypeRegistry::findType("ShapeLayerComponent");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(PhTypeRegistry::findType("VectorShapeLayerComponent"), type);
  const auto all = PhTypeRegistry::allTypes();
  EXPECT_EQ(std::ranges::count(all, type), 1);

  PhLayer layer("Layer");
  auto *made = dynamic_cast<PhShapeLayerComponent *>(
      layer.createNodeComponent("VectorShapeLayerComponent"));
  ASSERT_NE(made, nullptr);
  EXPECT_EQ(made->kind(), Kind::Path);
  EXPECT_EQ(layer.findNodeComponent("VectorShapeLayerComponent"), made);

  PhLayer other("Other");
  made = dynamic_cast<PhShapeLayerComponent *>(
      other.createNodeComponent("ShapeLayerComponent"));
  ASSERT_NE(made, nullptr);
  EXPECT_EQ(made->kind(), Kind::Rectangle);
}

// A type of that name now, a script's say, is what the name says.
TEST(PhShapeLayerTest, ANameInUseIsNoFormerOne) {
  auto *shape = PhTypeRegistry::findType("ShapeLayerComponent");
  PhTypeRegistry::registerFormerName(shape, "OnceAShape", {});
  EXPECT_EQ(PhTypeRegistry::findType("OnceAShape"), shape);
  auto *script = PhTypeRegistry::registerDynamicType(
      "OnceAShape", PhTypeRegistry::findType("LayerComponent"));
  ASSERT_NE(script, nullptr);
  EXPECT_EQ(PhTypeRegistry::findType("OnceAShape"), script);
  PhTypeRegistry::unregisterDynamicType("OnceAShape");
  EXPECT_EQ(PhTypeRegistry::findType("OnceAShape"), shape);
}
