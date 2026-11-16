#include "render/PhVectorShape2d.hpp"

#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhShape2d.hpp"
#include "scene/composite/components/PhVectorShapeLayerComponent.hpp"
#include "scene/composite/components/PhVectorShapeMaterial2d.hpp"
#include "serialization/PhSerializer.hpp"

#include <cmath>
#include <cstring>

#include <gtest/gtest.h>

namespace {
void expectVecNear(const PhVector2f &a, const PhVector2f &b,
                   float eps = 1e-4f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}

bool hasVertexNear(const PhVectorShapeMesh &mesh, const PhVector2f &position,
                   float alpha, float eps = 1e-4f) {
  for (size_t i = 0; i < mesh.positions.size(); ++i) {
    if (std::abs(mesh.positions[i].x() - position.x()) < eps &&
        std::abs(mesh.positions[i].y() - position.y()) < eps &&
        std::abs(mesh.alphas[i] - alpha) < eps)
      return true;
  }
  return false;
}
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

// A straight-edge polygon tessellates to a valid filled mesh (alpha 1).
TEST(PhVectorShape2dTest, BuildMeshFilled) {
  PhVectorShape2d m;
  PhVectorShapeMesh mesh = m.buildMesh();
  ASSERT_FALSE(mesh.empty());
  EXPECT_EQ(mesh.positions.size(), mesh.alphas.size());
  EXPECT_EQ(mesh.indices.size() % 3u, 0u);
  for (uint32_t i : mesh.indices)
    EXPECT_LT(i, mesh.positions.size());
  for (float a : mesh.alphas)
    EXPECT_FLOAT_EQ(a, 1.0f); // no fade => solid
}

// A non-zero fade adds an outward feather skirt with alpha-0 vertices.
TEST(PhVectorShape2dTest, FadeAddsFeatherSkirt) {
  PhVectorShape2d solid;
  const size_t solidVerts = solid.buildMesh().positions.size();

  PhVectorShape2d feathered;
  feathered.setFadeWidth(0.05f);
  PhVectorShapeMesh mesh = feathered.buildMesh();
  EXPECT_GT(mesh.positions.size(), solidVerts);
  EXPECT_EQ(mesh.positions.size(), mesh.alphas.size());
  bool hasZero = false, hasOne = false;
  for (float a : mesh.alphas) {
    hasZero = hasZero || a == 0.0f;
    hasOne = hasOne || a == 1.0f;
  }
  EXPECT_TRUE(hasZero);
  EXPECT_TRUE(hasOne);
}

TEST(PhVectorShape2dTest, FadeUsesParallelStripsAndRoundConvexJoins) {
  PhVectorShape2d shape;
  // The middle key has an interior angle of exactly 120 degrees.
  shape.setPoints({PhVector2f(-1.0f, 0.0f), PhVector2f(0.0f, 0.0f),
                   PhVector2f(0.5f, 0.8660254f)});
  shape.setFadeWidth(0.1f);
  const PhVectorShapeMesh mesh = shape.buildMesh();

  // The incoming edge has an exactly parallel outer edge. The old averaged
  // normals pulled both endpoints inward from these positions.
  EXPECT_TRUE(hasVertexNear(mesh, PhVector2f(-1.0f, -0.1f), 0.0f));
  EXPECT_TRUE(hasVertexNear(mesh, PhVector2f(0.0f, -0.1f), 0.0f));

  // The 120-degree key is joined by an arc rather than one bisector vertex.
  const PhVector2f key(0.0f, 0.0f);
  int outerArcVertices = 0;
  for (size_t i = 0; i < mesh.positions.size(); ++i) {
    const PhVector2f delta = mesh.positions[i] - key;
    if (mesh.alphas[i] < 1e-4f && delta.x() >= -1e-4f && delta.y() <= 1e-4f &&
        std::abs(std::hypot(delta.x(), delta.y()) - 0.1f) < 1e-4f)
      ++outerArcVertices;
  }
  EXPECT_GE(outerArcVertices, 5);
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
  PhVectorShapeLayerComponent component;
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

TEST(PhVectorShape2dTest, ConcaveFadeTrimsParallelStripsForEitherWinding) {
  const std::vector<std::vector<PhVector2f>> contours = {
      {PhVector2f(0.0f, 0.0f), PhVector2f(2.0f, 0.0f), PhVector2f(2.0f, 2.0f),
       PhVector2f(1.0f, 1.0f), PhVector2f(0.0f, 2.0f)},
      {PhVector2f(0.0f, 2.0f), PhVector2f(1.0f, 1.0f), PhVector2f(2.0f, 2.0f),
       PhVector2f(2.0f, 0.0f), PhVector2f(0.0f, 0.0f)},
  };

  for (const auto &points : contours) {
    PhVectorShape2d shape;
    shape.setPoints(points);
    shape.setFadeWidth(0.1f);
    const PhVectorShapeMesh mesh = shape.buildMesh();

    // The parallel strips stop before the key and two solid-edge triangles meet
    // at the zero-alpha miter. No strip is skewed and no fan is generated.
    const float offset = std::sqrt(0.5f) * 0.1f;
    EXPECT_TRUE(
        hasVertexNear(mesh, PhVector2f(1.0f - offset, 1.0f + offset), 1.0f));
    EXPECT_TRUE(
        hasVertexNear(mesh, PhVector2f(1.0f + offset, 1.0f + offset), 1.0f));
    EXPECT_TRUE(hasVertexNear(
        mesh, PhVector2f(1.0f, 1.0f + std::sqrt(2.0f) * 0.1f), 0.0f));
    for (uint32_t index : mesh.indices)
      EXPECT_LT(index, mesh.positions.size());
  }
}

TEST(PhVectorShape2dTest, FadeGammaClampsAndReachesMaterial) {
  PhVectorShape2d shape;
  shape.setFadeGamma(0.0f);
  EXPECT_FLOAT_EQ(shape.fadeGamma(), 0.01f);

  PhVectorShapeLayerComponent component;
  component.setFadeGamma(2.2f);
  EXPECT_FLOAT_EQ(component.getFadeGamma(), 2.2f);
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
