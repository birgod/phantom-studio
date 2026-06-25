#include "PhWarp2d.hpp"
#include "PhReflection.hpp"
#include "PhSerializer.hpp"
#include "PhTypeRegistry.hpp"
#include "PhWarpComponent2d.hpp"
#include <gtest/gtest.h>

namespace {
void expectVecNear(const PhVector2f &a, const PhVector2f &b,
                   float eps = 1e-4f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}
} // namespace

// An untouched grid is the identity map in both modes.
TEST(PhWarp2dTest, IdentityEvaluate) {
  PhWarp2d keystone;
  keystone.setMode(PhWarpMode::Keystone);
  PhWarp2d warp;
  warp.setMode(PhWarpMode::Warp);
  for (float v = 0.0f; v <= 1.0f; v += 0.25f) {
    for (float u = 0.0f; u <= 1.0f; u += 0.25f) {
      expectVecNear(keystone.evaluate(u, v), PhVector2f(u, v));
      expectVecNear(warp.evaluate(u, v), PhVector2f(u, v));
    }
  }
}

// Keystone evaluation passes through the four moved corners exactly.
TEST(PhWarp2dTest, KeystoneCornersExact) {
  PhWarp2d w;
  w.setMode(PhWarpMode::Keystone);
  w.setControlPoint(0, 0, PhVector2f(0.1f, 0.2f)); // TL
  w.setControlPoint(1, 0, PhVector2f(0.9f, 0.0f)); // TR
  w.setControlPoint(1, 1, PhVector2f(1.0f, 1.0f)); // BR
  w.setControlPoint(0, 1, PhVector2f(0.0f, 0.8f)); // BL
  expectVecNear(w.evaluate(0.0f, 0.0f), PhVector2f(0.1f, 0.2f));
  expectVecNear(w.evaluate(1.0f, 0.0f), PhVector2f(0.9f, 0.0f));
  expectVecNear(w.evaluate(1.0f, 1.0f), PhVector2f(1.0f, 1.0f));
  expectVecNear(w.evaluate(0.0f, 1.0f), PhVector2f(0.0f, 0.8f));
}

// Changing grid resolution resamples the existing deformation, so the shape at
// shared parametric coordinates is preserved.
TEST(PhWarp2dTest, GridResamplePreservesShape) {
  PhWarp2d w;
  w.setMode(PhWarpMode::Warp);
  w.setControlPoint(1, 0, PhVector2f(1.2f, -0.1f)); // pull a corner out

  PhVector2f before[3][3];
  for (int j = 0; j < 3; ++j)
    for (int i = 0; i < 3; ++i)
      before[j][i] = w.evaluate(i * 0.5f, j * 0.5f);

  w.setGrid(5, 5);
  EXPECT_EQ(w.gridCols(), 5);
  for (int j = 0; j < 3; ++j)
    for (int i = 0; i < 3; ++i)
      expectVecNear(w.evaluate(i * 0.5f, j * 0.5f), before[j][i], 1e-3f);
}

// Switching Warp -> Keystone collapses to a 2x2 grid keeping the corners.
TEST(PhWarp2dTest, ModeSwitchKeepsCorners) {
  PhWarp2d w;
  w.setMode(PhWarpMode::Warp);
  w.setGrid(4, 4);
  w.setControlPoint(0, 0, PhVector2f(0.2f, 0.3f));
  const PhVector2f tl = w.evaluate(0.0f, 0.0f);

  w.setMode(PhWarpMode::Keystone);
  EXPECT_EQ(w.gridCols(), 2);
  EXPECT_EQ(w.gridRows(), 2);
  expectVecNear(w.evaluate(0.0f, 0.0f), tl, 1e-3f);
}

TEST(PhWarp2dTest, BuildMeshCounts) {
  PhWarp2d w;
  w.setMode(PhWarpMode::Warp);
  w.setGrid(3, 2);
  w.setTessellation(4);
  PhWarpMesh mesh = w.buildMesh();
  const int nu = (3 - 1) * 4 + 1;
  const int nv = (2 - 1) * 4 + 1;
  EXPECT_EQ(mesh.positions.size(), static_cast<size_t>(nu * nv));
  EXPECT_EQ(mesh.uvs.size(), mesh.positions.size());
  EXPECT_EQ(mesh.indices.size(), static_cast<size_t>((nu - 1) * (nv - 1) * 6));
}

// The component exposes flat inspector properties that forward to the warp;
// they are transient (only the `warp` object is serialized).
TEST(PhWarp2dTest, ComponentFlatPropertiesAndSerialization) {
  PhWarpComponent2d comp;
  comp.setWarpMode(PhWarpMode::Warp);
  comp.setGridColumns(4);
  comp.setGridRows(3);
  comp.setWarpInterpolation(PhSplineInterpolation::Monotone);
  comp.setTessellation(10);

  EXPECT_EQ(comp.getWarpMode(), PhWarpMode::Warp);
  EXPECT_EQ(comp.getGridColumns(), 4);
  EXPECT_EQ(comp.getGridRows(), 3);
  EXPECT_EQ(comp.getWarpInterpolation(), PhSplineInterpolation::Monotone);
  EXPECT_EQ(comp.getTessellation(), 10);

  auto *ti = PhTypeRegistry::getType<PhWarpComponent2d>();
  ASSERT_NE(ti, nullptr);
  const std::string toml =
      PhSerializer::serializeToString(&comp, ti, PhSerializer::Format::TOML);
  // The component's flat forwarding props are transient: their component-level
  // keys are absent (the data is persisted by the nested `warp` object, which
  // carries its own mode/interpolation/grid fields).
  EXPECT_EQ(toml.find("warpMode"), std::string::npos);
  EXPECT_EQ(toml.find("gridColumns"), std::string::npos);
  EXPECT_NE(toml.find("warp"), std::string::npos);

  PhWarpComponent2d dst;
  ASSERT_TRUE(PhSerializer::deserializeFromString(&dst, ti, toml,
                                                  PhSerializer::Format::TOML));
  EXPECT_EQ(dst.getWarpMode(), PhWarpMode::Warp);
  EXPECT_EQ(dst.getGridColumns(), 4);
  EXPECT_EQ(dst.getGridRows(), 3);
  EXPECT_EQ(dst.getWarpInterpolation(), PhSplineInterpolation::Monotone);
  EXPECT_EQ(dst.getTessellation(), 10);
}

// End-to-end reflection serialization: exercises the value-object container
// path (controlPoints is a std::vector<PhVector2f>).
TEST(PhWarp2dTest, SerializationRoundtrip) {
  PhWarp2d src;
  src.setMode(PhWarpMode::Warp);
  src.setGrid(3, 3);
  src.setInterpolation(PhSplineInterpolation::Bezier);
  src.setTessellation(8);
  src.setControlPoint(1, 1, PhVector2f(0.55f, 0.45f));

  auto *ti = PhTypeRegistry::getType<PhWarp2d>();
  ASSERT_NE(ti, nullptr);
  const std::string toml =
      PhSerializer::serializeToString(&src, ti, PhSerializer::Format::TOML);

  PhWarp2d dst;
  ASSERT_TRUE(PhSerializer::deserializeFromString(&dst, ti, toml,
                                                  PhSerializer::Format::TOML));

  EXPECT_EQ(dst.mode(), PhWarpMode::Warp);
  EXPECT_EQ(dst.interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_EQ(dst.tessellation(), 8);
  EXPECT_EQ(dst.gridCols(), 3);
  EXPECT_EQ(dst.gridRows(), 3);
  ASSERT_EQ(dst.controlPoints().size(), 9u);
  expectVecNear(dst.controlPoint(1, 1), PhVector2f(0.55f, 0.45f));
}
