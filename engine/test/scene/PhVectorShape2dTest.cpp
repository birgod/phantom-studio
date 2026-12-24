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
