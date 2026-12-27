#include "render/PhVectorShape2d.hpp"

#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"
#include "serialization/PhSerializer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

namespace {
void expectVecNear(const PhVector2f &a, const PhVector2f &b,
                   float eps = 1e-4f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

// Of a layer of 200 by 100 pixels, whose shape is half of it each way.
struct LineFixture {
  PhLayer layer{"Shape"};
  std::shared_ptr<PhShapeLayerComponent> component =
      std::make_shared<PhShapeLayerComponent>();

  LineFixture() {
    layer.setSize({200.0f, 100.0f});
    layer.addComponent(component);
    component->setKind(PhShapeLayerComponent::Kind::Path);
    component->setFillColor(PhColor::Black);
    PhVectorShape2d shape;
    shape.setPoints({PhVector2f(0.25f, 0.25f), PhVector2f(0.75f, 0.25f),
                     PhVector2f(0.75f, 0.75f), PhVector2f(0.25f, 0.75f)});
    component->setVectorShape(shape);
  }
  const PhShape2d *line() {
    component->onUpdateContent();
    const auto lines = component->overlays();
    return lines.empty() ? nullptr : lines.front().shape;
  }
  // How much of the layer the line covers, in its pixels.
  float covered() {
    const PhShape2d *shape = line();
    if (!shape)
      return 0.0f;
    EXPECT_EQ(shape->layout, PhVertexLayout2d::PosAlpha);
    const auto at = [&](size_t i) {
      const size_t v = shape->indices[i] * 3u;
      return PhVector2f(shape->vertices[v] * layer.size().x(),
                        shape->vertices[v + 1] * layer.size().y());
    };
    float sum = 0.0f;
    for (size_t i = 0; i + 2 < shape->indices.size(); i += 3) {
      const PhVector2f a = at(i), b = at(i + 1), c = at(i + 2);
      sum += std::abs((b.x() - a.x()) * (c.y() - a.y()) -
                      (b.y() - a.y()) * (c.x() - a.x())) *
             0.5f;
    }
    return sum;
  }
  // From the first corner to the last, in pixels.
  PhVector2f extent() {
    const PhShape2d *shape = line();
    PhVector2f least(1e9f, 1e9f), most(-1e9f, -1e9f);
    for (size_t i = 0; shape && i + 2 < shape->vertices.size(); i += 3) {
      least = {std::min(least.x(), shape->vertices[i]),
               std::min(least.y(), shape->vertices[i + 1])};
      most = {std::max(most.x(), shape->vertices[i]),
              std::max(most.y(), shape->vertices[i + 1])};
    }
    return {(most.x() - least.x()) * layer.size().x(),
            (most.y() - least.y()) * layer.size().y()};
  }
};
} // namespace

// A fresh shape is a closed quad inset in the unit square, no fade.
TEST(PhVectorShape2dTest, DefaultShape) {
  PhVectorShape2d m;
  EXPECT_EQ(m.pointCount(), 4u);
  EXPECT_FLOAT_EQ(m.fadeWidth(), 0.0f);
  EXPECT_FLOAT_EQ(m.fadeGamma(), 1.0f);
  expectVecNear(m.point(0), PhVector2f(0.2f, 0.2f));
  expectVecNear(m.point(2), PhVector2f(0.8f, 0.8f));
}

TEST(PhVectorShape2dTest, CurvedFadeBuildsAContinuousDistanceField) {
  PhVectorShape2d shape;
  shape.setPoints({PhVector2f(0.0f, 0.0f), PhVector2f(2.0f, 0.0f),
                   PhVector2f(2.0f, 2.0f), PhVector2f(1.0f, 1.0f),
                   PhVector2f(0.0f, 2.0f)});
  shape.setInterpolation(PhSplineInterpolation::Bezier);
  shape.setFadeWidth(1.0f);
  const PhVectorShapeDistanceField field = shape.buildDistanceField(128);

  ASSERT_FALSE(field.empty());
  EXPECT_LE(field.width, 128);
  EXPECT_LE(field.height, 128);
  EXPECT_EQ(field.alphas.size(),
            static_cast<size_t>(field.width * field.height));
  for (int x = 0; x < field.width; ++x) {
    EXPECT_EQ(field.alphas[x], 0);
    EXPECT_EQ(
        field.alphas[static_cast<size_t>(field.height - 1) * field.width + x],
        0);
  }
  for (int y = 0; y < field.height; ++y) {
    EXPECT_EQ(field.alphas[static_cast<size_t>(y) * field.width], 0);
    EXPECT_EQ(
        field.alphas[static_cast<size_t>(y) * field.width + field.width - 1],
        0);
  }
  bool transparent = false;
  bool feather = false;
  bool solid = false;
  for (uint8_t alpha : field.alphas) {
    transparent = transparent || alpha == 0;
    feather = feather || (alpha > 0 && alpha < 255);
    solid = solid || alpha == 255;
  }
  EXPECT_TRUE(transparent);
  EXPECT_TRUE(feather);
  EXPECT_TRUE(solid);
}

TEST(PhVectorShape2dTest, EveryFadeComponentUsesDistanceFieldQuad) {
  PhShapeLayerComponent component;
  component.setKind(PhShapeLayerComponent::Kind::Path);
  PhVectorShape2d selfIntersecting;
  selfIntersecting.setPoints({PhVector2f(0.2f, 0.4f), PhVector2f(0.3f, 0.8f),
                              PhVector2f(0.75f, 0.7f), PhVector2f(0.8f, 0.2f),
                              PhVector2f(0.6f, 1.3f)});
  selfIntersecting.setFadeWidth(0.2f);
  component.setVectorShape(std::move(selfIntersecting));
  component.onUpdateContent();

  ASSERT_NE(component.shape(), nullptr);
  EXPECT_EQ(component.shape()->layout, PhVertexLayout2d::PosUV);
  EXPECT_EQ(component.shape()->vertices.size(), 16);
  EXPECT_EQ(component.shape()->indices.size(), 6);
  auto *material =
      dynamic_cast<PhVectorShapeMaterial2d *>(component.material());
  ASSERT_NE(material, nullptr);
  EXPECT_TRUE(material->usesTexture());
  EXPECT_NE(material->textureResource(), nullptr);

  component.setInterpolation(PhSplineInterpolation::Bezier);
  component.onUpdateContent();
  EXPECT_EQ(component.shape()->layout, PhVertexLayout2d::PosUV);
  EXPECT_TRUE(material->usesTexture());
}

TEST(PhVectorShape2dTest, FadeGammaClampsAndReachesMaterial) {
  PhVectorShape2d shape;
  shape.setFadeGamma(0.0f);
  EXPECT_FLOAT_EQ(shape.fadeGamma(), 0.01f);

  PhShapeLayerComponent component;
  component.setKind(PhShapeLayerComponent::Kind::Path);
  component.setFadeGamma(2.2f);
  EXPECT_FLOAT_EQ(component.fadeGamma(), 2.2f);
  EXPECT_FLOAT_EQ(component.vectorShape().fadeGamma(), 2.2f);

  auto *material =
      dynamic_cast<PhVectorShapeMaterial2d *>(component.material());
  ASSERT_NE(material, nullptr);
  EXPECT_FLOAT_EQ(material->fadeGamma, 2.2f);

  const PhByteArray uniform =
      material->fragmentUniform(1.0f, false, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  ASSERT_EQ(uniform.size(), 32u);
  float packedGamma = 0.0f;
  std::memcpy(&packedGamma, uniform.data() + 16, sizeof(packedGamma));
  EXPECT_FLOAT_EQ(packedGamma, 2.2f);
}

// Linear outlines keep their exact vertices; the contour is not over-sampled.
TEST(PhVectorShape2dTest, LinearContourIsVertices) {
  PhVectorShape2d m;
  EXPECT_EQ(m.contour().size(), 4u);
}

// Every kind of curve is the same one as a path of cubics.
TEST(PhVectorShape2dTest, ThePathIsTheOutline) {
  using Curve = PhSplineInterpolation;
  for (const Curve curve :
       {Curve::Linear, Curve::Bezier, Curve::CatmullRom, Curve::Monotone})
    for (const bool closed : {true, false}) {
      SCOPED_TRACE(static_cast<int>(curve) * 10 + closed);
      PhVectorShape2d m;
      m.setClosed(closed);
      m.setPoints({PhVector2f(0.1f, 0.1f), PhVector2f(0.9f, 0.2f),
                   PhVector2f(0.7f, 0.9f), PhVector2f(0.2f, 0.6f)});
      m.setInterpolation(curve);
      const auto lines =
          m.path().lines(PhVectorTransforms::kIdentity, 0.00001f);
      ASSERT_EQ(lines.size(), 1u);
      EXPECT_EQ(lines.front().closed, closed);
      for (const PhVector2f &on : m.contour()) {
        float nearest = 1.0f;
        for (const PhVector2f &point : lines.front().points)
          nearest = std::min(nearest, (point - on).norm());
        EXPECT_LT(nearest, 0.01f);
      }
    }
  PhVectorShape2d two;
  two.setPoints({PhVector2f(0.0f, 0.0f), PhVector2f(1.0f, 0.0f)});
  EXPECT_TRUE(two.path().steps.empty());
}

TEST(PhVectorShape2dTest, ClosedMonotoneContourDoesNotBulgeAtSeam) {
  PhVectorShape2d m;
  m.setInterpolation(PhSplineInterpolation::Monotone);
  m.setTessellation(8);

  const std::vector<PhVector2f> contour = m.contour();
  ASSERT_EQ(contour.size(), 32u);
  for (size_t i = 24; i < contour.size(); ++i) {
    EXPECT_NEAR(contour[i].x(), 0.2f, 1e-4f);
    EXPECT_GE(contour[i].y(), 0.2f - 1e-4f);
    EXPECT_LE(contour[i].y(), 0.8f + 1e-4f);
  }
}

// Editing points preserves the closed outline.
TEST(PhVectorShape2dTest, PointEditing) {
  PhVectorShape2d m;
  m.addPoint(PhVector2f(0.5f, 1.0f));
  EXPECT_EQ(m.pointCount(), 5u);
  m.setPoint(4, PhVector2f(0.5f, 0.95f));
  expectVecNear(m.point(4), PhVector2f(0.5f, 0.95f));
  m.removePoint(4);
  EXPECT_EQ(m.pointCount(), 4u);
  m.removePoint(0);
  m.removePoint(0);
  EXPECT_EQ(m.pointCount(), 3u); // cannot go below a triangle
}

// Reflection serialization round-trips scalars and the knot container.
TEST(PhVectorShape2dTest, SerializationRoundtrip) {
  PhVectorShape2d src;
  src.setInterpolation(PhSplineInterpolation::Bezier);
  src.setFadeWidth(0.05f);
  src.setFadeGamma(2.2f);
  src.setTessellation(12);
  src.setPoints(
      {PhVector2f(0.1f, 0.1f), PhVector2f(0.9f, 0.2f), PhVector2f(0.7f, 0.9f)});

  auto *ti = PhTypeRegistry::getType<PhVectorShape2d>();
  ASSERT_NE(ti, nullptr);
  const std::string toml =
      PhSerializer::serializeToString(&src, ti, PhSerializer::Format::TOML);

  PhVectorShape2d dst;
  ASSERT_TRUE(PhSerializer::deserializeFromString(&dst, ti, toml,
                                                  PhSerializer::Format::TOML));
  EXPECT_EQ(dst.interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_FLOAT_EQ(dst.fadeWidth(), 0.05f);
  EXPECT_FLOAT_EQ(dst.fadeGamma(), 2.2f);
  EXPECT_EQ(dst.tessellation(), 12);
  ASSERT_EQ(dst.pointCount(), 3u);
  expectVecNear(dst.point(1), PhVector2f(0.9f, 0.2f));
}

// An open outline is a line: it has two ends, and nothing is inside of it.
TEST(PhVectorShape2dTest, AnOpenOutlineHasNoInside) {
  PhVectorShape2d m;
  EXPECT_TRUE(m.closed());
  m.setClosed(false);
  m.setPoints(
      {PhVector2f(0.0f, 0.0f), PhVector2f(1.0f, 0.0f), PhVector2f(1.0f, 1.0f)});
  EXPECT_FALSE(m.closed()) << "other points do not close it";
  m.setKnots(m.knots());
  EXPECT_FALSE(m.closed());
  EXPECT_EQ(m.contour().size(), 3u);
  EXPECT_NE(m.path().steps.back(), PhVectorPath::Step::Close);
  m.setFadeWidth(0.1f);
  EXPECT_TRUE(m.buildDistanceField(64).empty());

  m.setInterpolation(PhSplineInterpolation::CatmullRom);
  expectVecNear(m.contour().front(), PhVector2f(0.0f, 0.0f));
  expectVecNear(m.contour().back(), PhVector2f(1.0f, 1.0f));

  m.removePoint(1);
  m.removePoint(0);
  EXPECT_EQ(m.pointCount(), 2u) << "its two ends stay";
  EXPECT_GE(m.contour().size(), 2u);
  m.setClosed(true);
  EXPECT_TRUE(m.contour().empty()) << "two points are no way round";

  // Kept in a file, whichever comes first there.
  PhVectorShape2d open;
  open.setClosed(false);
  auto *ti = PhTypeRegistry::getType<PhVectorShape2d>();
  ASSERT_NE(ti, nullptr);
  const std::string toml =
      PhSerializer::serializeToString(&open, ti, PhSerializer::Format::TOML);
  PhVectorShape2d read;
  ASSERT_TRUE(PhSerializer::deserializeFromString(&read, ti, toml,
                                                  PhSerializer::Format::TOML));
  EXPECT_FALSE(read.closed());
  EXPECT_EQ(read.pointCount(), 4u);
}

TEST(PhVectorShape2dTest, ALineIsAsWideInPixelsHoweverTheLayerIsStretched) {
  LineFixture fixture;
  auto &component = *fixture.component;
  EXPECT_EQ(fixture.line(), nullptr) << "none unless it is asked for";

  component.setLineWidth(4.0f);
  // Around 100 by 50 pixels, half of it outside.
  EXPECT_NEAR(fixture.covered(), 104.0f * 54.0f - 96.0f * 46.0f, 0.1f);
  expectVecNear(fixture.extent(), PhVector2f(104.0f, 54.0f), 1e-3f);
  // Over the fill, in a colour of its own.
  component.setLineColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_FALSE(component.shape()->empty());
  const auto *material = dynamic_cast<const PhVectorShapeMaterial2d *>(
      component.overlays().front().material);
  ASSERT_NE(material, nullptr);
  EXPECT_FALSE(material->usesTexture());
  EXPECT_EQ(material->fillColor, PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  EXPECT_EQ(component.fillColor(), PhColor(0.0f, 0.0f, 0.0f, 1.0f));

  fixture.layer.setSize({400.0f, 100.0f});
  expectVecNear(fixture.extent(), PhVector2f(204.0f, 54.0f), 1e-3f);
  // Nothing is made anew while nothing changes.
  const uint64_t before = fixture.line()->revision;
  EXPECT_EQ(fixture.line()->revision, before);

  component.setLineWidth(0.0f);
  EXPECT_EQ(fixture.line(), nullptr);
}

TEST(PhVectorShape2dTest, ALineIsDashedAndInPartWithoutTheFillBeingMadeAnew) {
  LineFixture fixture;
  auto &component = *fixture.component;
  component.setFadeWidth(0.1f);
  component.setLineWidth(2.0f);
  component.setDash(10.0f);
  component.setGap(5.0f);
  // 300 all around: twenty pieces.
  EXPECT_NEAR(fixture.covered(), 20.0f * 10.0f * 2.0f, 0.5f);
  const uint64_t fill = component.shape()->revision;
  const uint64_t line = fixture.line()->revision;
  component.setDashOffset(3.0f);
  EXPECT_GT(fixture.line()->revision, line);
  component.setLineStart(0.5f);
  EXPECT_NEAR(fixture.covered(), 200.0f, 5.0f);
  component.setLineStart(0.75f);
  component.setLineEnd(1.25f);
  EXPECT_NEAR(fixture.covered(), 200.0f, 5.0f) << "on past the first point";
  EXPECT_EQ(component.shape()->revision, fill);

  // What is no number, or less than none, changes nothing for the worse.
  component.setLineEnd(std::numeric_limits<float>::quiet_NaN());
  EXPECT_FLOAT_EQ(component.lineEnd(), 1.25f);
  component.setDash(-1.0f);
  EXPECT_FLOAT_EQ(component.dash(), 0.0f);
}

TEST(PhVectorShape2dTest, AnOpenOutlineIsALineAlone) {
  LineFixture fixture;
  auto &component = *fixture.component;
  component.setLineWidth(2.0f);
  component.setClosed(false);
  // Three sides, and half a circle at each end.
  EXPECT_NEAR(fixture.covered(), 250.0f * 2.0f + 3.1416f, 0.3f);
  EXPECT_TRUE(component.shape()->empty());
  EXPECT_EQ(component.overlays().size(), 1u);
  component.setClosed(true);
  EXPECT_NEAR(fixture.covered(), 300.0f * 2.0f, 0.3f);
  EXPECT_FALSE(component.shape()->empty());
}

namespace {

PhVectorShape2d polygonOf(int corners, float radius, float turned = 0.0f,
                          const PhVector2f &middle = {0.5f, 0.5f}) {
  std::vector<PhVector2f> points;
  for (int i = 0; i < corners; ++i) {
    const float angle = turned + 6.2831853f * i / corners;
    points.push_back(middle +
                     PhVector2f(std::cos(angle), std::sin(angle)) * radius);
  }
  PhVectorShape2d shape;
  shape.setPoints(std::move(points));
  return shape;
}

double areaOf(const PhVectorShape2d &shape) {
  const auto points = shape.contour();
  double area = 0.0;
  for (size_t i = 0; i < points.size(); ++i) {
    const PhVector2f &a = points[i], &b = points[(i + 1) % points.size()];
    area += (a.x() * b.y() - a.y() * b.x()) / 2.0;
  }
  return area;
}

// How far the points of one outline are off the other, at the most.
double offFrom(const PhVectorShape2d &shape, const PhVectorShape2d &other) {
  const auto line = other.contour();
  double most = 0.0;
  for (const PhVector2f &p : shape.contour()) {
    double least = 1e9;
    for (size_t i = 0; i < line.size(); ++i) {
      const PhVector2f a = line[i], along = line[(i + 1) % line.size()] - a;
      const float u =
          std::clamp((p - a).dot(along) / std::max(along.squaredNorm(), 1e-12f),
                     0.0f, 1.0f);
      least = std::min<double>(least, (a + along * u - p).norm());
    }
    most = std::max(most, least);
  }
  return most;
}

} // namespace

TEST(PhVectorShape2dTest, BetweenTwoOfAsManyPointsEachGoesToItsOwn) {
  PhVectorShape2d a = polygonOf(4, 0.2f), b = polygonOf(4, 0.4f, 0.5f);
  a.setFadeWidth(0.1f);
  b.setFadeWidth(0.3f);
  const PhVectorShape2d half = PhVectorShape2d::between(a, b, 0.5f);
  EXPECT_EQ(half.interpolation(), PhSplineInterpolation::Linear);
  EXPECT_FLOAT_EQ(half.fadeWidth(), 0.2f);
  ASSERT_EQ(half.pointCount(), 4u);
  for (int i = 0; i < 4; ++i)
    expectVecNear(half.point(i), (a.point(i) + b.point(i)) * 0.5f);
  // On past the end, for an ease that goes there.
  const PhVectorShape2d past = PhVectorShape2d::between(a, b, 1.5f);
  expectVecNear(past.point(1), a.point(1) + (b.point(1) - a.point(1)) * 1.5f);
  EXPECT_EQ(PhVectorShape2d::between(a, b, 1.0f).fadeWidth(), 0.3f);

  // Straight to bent, a quarter of the bend at a quarter of the way.
  b = a;
  b.setInterpolation(PhSplineInterpolation::Bezier);
  const PhVectorShape2d bent = PhVectorShape2d::between(a, b, 0.25f);
  ASSERT_EQ(bent.pointCount(), 4u);
  expectVecNear(bent.knots()[2].outTangent, b.knots()[2].outTangent * 0.25f);
}

// Whatever they are made of, it begins as the one, ends as the other and is
// neither turned over nor crossed on the way.
TEST(PhVectorShape2dTest, BetweenTwoOfOtherPointsNothingJumps) {
  PhVectorShape2d round = polygonOf(4, 0.4f);
  round.setInterpolation(PhSplineInterpolation::Bezier);
  PhVectorShape2d star = polygonOf(10, 0.4f, -1.5707963f);
  for (int i = 1; i < 10; i += 2)
    star.setPoint(i, PhVector2f(0.5f, 0.5f) +
                         (star.point(i) - PhVector2f(0.5f, 0.5f)) * 0.4f);
  // The other way around, and begun elsewhere.
  PhVectorShape2d back = polygonOf(7, 0.3f, 2.0f);
  std::vector<PhVector2f> points = back.points();
  std::reverse(points.begin(), points.end());
  back.setPoints(points);
  PhVectorShape2d spot = polygonOf(3, 0.0f);

  const PhVectorShape2d shapes[] = {round, star, back, spot,
                                    polygonOf(3, 0.35f, 1.0f)};
  for (const PhVectorShape2d &a : shapes)
    for (const PhVectorShape2d &b : shapes) {
      const size_t from = &a - shapes, to = &b - shapes;
      if (from == to)
        continue;
      const auto at = [&](float u) {
        return PhVectorShape2d::between(a, b, u);
      };
      EXPECT_LT(offFrom(a, at(0.0001f)), 0.002) << from << " to " << to;
      EXPECT_LT(offFrom(at(0.0001f), a), 0.002) << from << " to " << to;
      EXPECT_LT(offFrom(b, at(0.9999f)), 0.002) << from << " to " << to;
      EXPECT_LT(offFrom(at(0.9999f), b), 0.002) << from << " to " << to;
      if (a.pointCount() == b.pointCount())
        continue; // each point to its own, wherever that is
      const double least = std::min(std::abs(areaOf(a)), std::abs(areaOf(b)));
      EXPECT_GT(std::abs(areaOf(at(0.5f))), 0.4 * least)
          << from << " to " << to;
    }
}

// More points along the same outline are the same outline, all of the way.
TEST(PhVectorShape2dTest, BetweenOneAndItsFinerSelfNothingMoves) {
  PhVectorShape2d coarse = polygonOf(5, 0.4f);
  coarse.setInterpolation(PhSplineInterpolation::Bezier);
  PhSpline2f finer = coarse.outline();
  finer.splitSegment(3, 0.3f);
  finer.splitSegment(1, 0.6f);
  finer.splitSegment(1, 0.5f);
  PhVectorShape2d fine = coarse;
  fine.setOutline(finer);
  for (const float u : {0.25f, 0.5f, 0.75f}) {
    EXPECT_LT(offFrom(PhVectorShape2d::between(coarse, fine, u), coarse),
              0.005);
    EXPECT_LT(offFrom(PhVectorShape2d::between(fine, coarse, u), coarse),
              0.005);
  }
}

// Of as many points each would go to its own, a quarter of a corner round.
TEST(PhVectorShape2dTest, MatchedASquareDoesNotTurnIntoACircle) {
  const PhVectorShape2d square = polygonOf(4, 0.4f, 0.7853982f);
  PhVectorShape2d circle =
      PhVectorShape2d::ofPath(PhVectorPath::ellipse({0.5f, 0.5f}, {0.4f, 0.4f}))
          .at(0);
  const auto [a, b] = PhVectorShape2d::matched(square, circle);
  EXPECT_EQ(a.pointCount(), b.pointCount());
  EXPECT_LT(offFrom(a, square), 1e-4);
  EXPECT_LT(offFrom(square, a), 1e-4);
  EXPECT_LT(offFrom(b, circle), 1e-3);
  EXPECT_LT(offFrom(circle, b), 1e-3);
  // Every point goes straight out from the middle, as far as it has to.
  const PhVector2f middle(0.5f, 0.5f);
  for (size_t i = 0; i < a.pointCount(); ++i) {
    const PhVector2f from = a.point(static_cast<int>(i)) - middle;
    const PhVector2f to = b.point(static_cast<int>(i)) - middle;
    EXPECT_GT(from.normalized().dot(to.normalized()), 0.999f) << i;
  }
  EXPECT_GT(std::abs(areaOf(PhVectorShape2d::between(a, b, 0.5f))),
            std::abs(areaOf(square)));
}

TEST(PhVectorShape2dTest, MatchedTheyStayWhatTheyAre) {
  PhVectorShape2d star = polygonOf(10, 0.4f, -1.5707963f);
  for (int i = 1; i < 10; i += 2)
    star.setPoint(i, PhVector2f(0.5f, 0.5f) +
                         (star.point(i) - PhVector2f(0.5f, 0.5f)) * 0.4f);
  // The other way around, and begun elsewhere.
  PhVectorShape2d back = polygonOf(7, 0.3f, 2.0f);
  std::vector<PhVector2f> points = back.points();
  std::reverse(points.begin(), points.end());
  back.setPoints(points);
  const PhVectorShape2d shapes[] = {star, back, polygonOf(4, 0.3f),
                                    polygonOf(3, 0.35f, 1.0f)};
  for (const PhVectorShape2d &from : shapes)
    for (const PhVectorShape2d &to : shapes) {
      const auto [a, b] = PhVectorShape2d::matched(from, to);
      ASSERT_EQ(a.pointCount(), b.pointCount());
      EXPECT_LT(offFrom(a, from), 1e-3);
      EXPECT_LT(offFrom(from, a), 1e-3);
      EXPECT_LT(offFrom(b, to), 1e-3);
      EXPECT_LT(offFrom(to, b), 1e-3);
      EXPECT_GT(areaOf(a) * areaOf(b), 0.0);
      const double least = std::min(std::abs(areaOf(a)), std::abs(areaOf(b)));
      EXPECT_GT(std::abs(areaOf(PhVectorShape2d::between(a, b, 0.5f))),
                0.6 * least);
    }

  // A line goes along the other the same way.
  PhVectorShape2d line, other;
  for (PhVectorShape2d *each : {&line, &other})
    each->setClosed(false);
  line.setPoints({{0.0f, 0.5f}, {1.0f, 0.5f}});
  other.setPoints({{1.0f, 0.0f}, {0.5f, 0.2f}, {0.0f, 0.0f}});
  const auto [a, b] = PhVectorShape2d::matched(line, other);
  ASSERT_EQ(a.pointCount(), 3u);
  ASSERT_EQ(b.pointCount(), 3u);
  expectVecNear(b.point(0), PhVector2f(0.0f, 0.0f));
  expectVecNear(a.point(1), PhVector2f(0.5f, 0.5f), 1e-3f);
  // Closed or not, that is another matter.
  EXPECT_EQ(PhVectorShape2d::matched(line, star).second.pointCount(), 10u);
}

TEST(PhVectorShape2dTest, IsMadeOfTheOutlinesOfAPath) {
  PhVectorPath path = PhVectorPath::rect(0.0f, 0.0f, 1.0f, 0.5f);
  path.moveTo({0.0f, 0.0f}).cubicTo({0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 0.0f});
  const auto shapes = PhVectorShape2d::ofPath(path);
  ASSERT_EQ(shapes.size(), 2u);
  EXPECT_TRUE(shapes[0].closed());
  EXPECT_EQ(shapes[0].pointCount(), 4u);
  EXPECT_EQ(shapes[0].interpolation(), PhSplineInterpolation::Linear);
  EXPECT_FALSE(shapes[1].closed());
  ASSERT_EQ(shapes[1].pointCount(), 2u);
  expectVecNear(shapes[1].knots()[1].inTangent, PhVector2f(0.0f, 1.0f));

  // Turned by a quarter, and moved.
  const auto moved = shapes[1].moved({0.0f, 1.0f, -1.0f, 0.0f, 3.0f, 0.0f});
  expectVecNear(moved.point(1), PhVector2f(3.0f, 1.0f));
  expectVecNear(moved.knots()[0].outTangent, PhVector2f(-1.0f, 0.0f));
}

TEST(PhVectorShape2dTest, BetweenALineAndAClosedOne) {
  PhVectorShape2d line, square = polygonOf(4, 0.4f);
  line.setClosed(false);
  line.setPoints({{0.0f, 0.5f}, {1.0f, 0.5f}});
  const PhVectorShape2d opening =
      PhVectorShape2d::between(line, square, 0.999f);
  EXPECT_FALSE(opening.closed());
  // All the way around, back to where it began.
  expectVecNear(opening.points().front(), square.point(0), 0.002f);
  expectVecNear(opening.points().back(), square.point(0), 0.002f);
  EXPECT_LT(offFrom(square, opening), 0.002);
  EXPECT_TRUE(PhVectorShape2d::between(square, line, 0.5f).closed());

  // With nothing to go to, it stays.
  PhVectorShape2d none;
  none.setPoints({});
  EXPECT_EQ(PhVectorShape2d::between(square, none, 0.5f).pointCount(), 4u);
  EXPECT_EQ(PhVectorShape2d::between(none, square, 0.5f).pointCount(), 0u);
}
