#include <core/PhMeshModify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhSoftMesh.hpp>
#include <math/PhQuaternion.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <utility>

#include <gtest/gtest.h>

// A mesh as points for a solver, and the mesh hung on them.
namespace {

using Form = PhSoftMesh::Form;

// How far the mesh is from itself when no point of it has moved.
float offAtRest(const PhSoftMesh &soft, const PhMesh3d &mesh) {
  const auto drawn = soft.drawn(soft.points());
  const PhAABB &is = drawn->localBounds(), &was = mesh.localBounds();
  return std::max((is.min - was.min).toEigen().cwiseAbs().maxCoeff(),
                  (is.max - was.max).toEigen().cwiseAbs().maxCoeff());
}

// How many edges of its triangles have just one triangle.
size_t openEdges(const std::vector<uint32_t> &corners) {
  std::map<std::pair<uint32_t, uint32_t>, int> edges;
  for (size_t i = 0; i + 2 < corners.size(); i += 3)
    for (int k = 0; k < 3; ++k) {
      const uint32_t a = corners[i + k], b = corners[i + (k + 1) % 3];
      ++edges[{std::min(a, b), std::max(a, b)}];
    }
  return static_cast<size_t>(std::ranges::count_if(
      edges, [](const auto &edge) { return edge.second == 1; }));
}

} // namespace

TEST(PhSoftMesh, ASheetOfTwoTrianglesGetsPointsToFoldBy) {
  const auto plane = PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 1.0f);
  const auto soft = PhSoftMesh::make(*plane, Form::Sheet, 500);
  ASSERT_TRUE(soft);
  EXPECT_LE(soft->points().size(), 500u);
  EXPECT_GE(soft->points().size(), 150u);
  EXPECT_FALSE(soft->isCoarser());
  EXPECT_NEAR(soft->extent(), 2.0f, 1e-4f);
  EXPECT_LT(offAtRest(*soft, *plane), 1e-5f);
  // A picture still lies on it from side to side.
  const auto drawn = soft->drawn(soft->points());
  float low = 1.0f, high = 0.0f;
  for (const auto &vertex : drawn->vertices()) {
    low = std::min(low, vertex.texCoord.x());
    high = std::max(high, vertex.texCoord.x());
  }
  EXPECT_FLOAT_EQ(low, 0.0f);
  EXPECT_FLOAT_EQ(high, 1.0f);
}

TEST(PhSoftMesh, ABoxDoesNotComeApartAtItsEdges) {
  // Its 24 vertices are in 8 places.
  const auto box = PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f);
  const auto soft = PhSoftMesh::make(*box, Form::Sheet, 400);
  ASSERT_TRUE(soft);
  EXPECT_EQ(openEdges(soft->elements()), 0u);
  // Still flat at rest, each side of it.
  const auto drawn = soft->drawn(soft->points());
  for (const auto &vertex : drawn->vertices())
    EXPECT_NEAR(vertex.normal.toEigen().cwiseAbs().maxCoeff(), 1.0f, 1e-3f);
}

TEST(PhSoftMesh, AFineMeshIsWorkedOutCoarserAndDrawnAsItIs) {
  const auto ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 128, 64);
  const auto soft = PhSoftMesh::make(*ball, Form::Sheet, 500);
  ASSERT_TRUE(soft);
  EXPECT_TRUE(soft->isCoarser());
  EXPECT_LE(soft->points().size(), 500u);
  EXPECT_GE(soft->points().size(), 400u);
  EXPECT_EQ(openEdges(soft->elements()), 0u);
  const auto drawn = soft->drawn(soft->points());
  EXPECT_GT(drawn->vertices().size(), 7000u);
  for (const auto &vertex : drawn->vertices())
    ASSERT_NEAR(vertex.position.norm(), 0.5f, 2e-3f);

  // Moved and turned as a whole, it is drawn moved and turned.
  const PhQuaternionf turn(Eigen::Quaternionf(
      Eigen::AngleAxisf(1.0f, Eigen::Vector3f(1, 2, 3).normalized())));
  std::vector<PhVector3f> points(soft->points());
  for (PhVector3f &point : points)
    point = PhVector3f(turn * point + PhVector3f(3.0f, 0.0f, 0.0f));
  const auto moved = soft->drawn(points);
  for (size_t v = 0; v < drawn->vertices().size(); ++v) {
    const PhVector3f wanted(turn * drawn->vertices()[v].position +
                            PhVector3f(3.0f, 0.0f, 0.0f));
    ASSERT_LT((moved->vertices()[v].position - wanted).norm(), 1e-4f);
    ASSERT_GT(
        moved->vertices()[v].normal.dot(turn * drawn->vertices()[v].normal),
        0.999f);
  }
}

TEST(PhSoftMesh, AFineSheetKeepsItsCornersAndItsBorder) {
  const auto plane = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makePlaneGeometry(1.0f, 1.0f), 6, false);
  const auto soft = PhSoftMesh::make(*plane, Form::Sheet, 300);
  ASSERT_TRUE(soft);
  EXPECT_TRUE(soft->isCoarser());
  EXPECT_LE(soft->points().size(), 300u);
  PhAABB bounds;
  float area = 0.0f;
  for (const PhVector3f &point : soft->points())
    bounds.expand(point);
  const auto &e = soft->elements();
  const auto &p = soft->points();
  for (size_t i = 0; i + 2 < e.size(); i += 3)
    area += 0.5f * (p[e[i + 1]] - p[e[i]]).cross(p[e[i + 2]] - p[e[i]]).norm();
  EXPECT_NEAR((bounds.max - bounds.min).norm(), std::sqrt(2.0f), 1e-4f);
  EXPECT_NEAR(area, 1.0f, 1e-3f);
  EXPECT_LT(offAtRest(*soft, *plane), 1e-4f);
}

TEST(PhSoftMesh, ASolidIsFilledAndHasNoElementInsideOut) {
  for (const auto &[mesh, volume] :
       {std::pair{PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 0.3f, 0.6f), 0.18f},
        std::pair{PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 32, 16), 0.52f},
        std::pair{PhPrimitiveMesh3d::makeTorusGeometry(0.5f, 0.15f), 0.22f}}) {
    const auto soft = PhSoftMesh::make(*mesh, Form::Solid, 300);
    ASSERT_TRUE(soft);
    EXPECT_LE(soft->points().size(), 300u);
    EXPECT_GE(soft->points().size(), 60u);
    const auto &e = soft->elements();
    const auto &p = soft->points();
    ASSERT_EQ(e.size() % 4, 0u);
    int up = 0, down = 0;
    for (size_t i = 0; i < e.size(); i += 4) {
      const float six = (p[e[i + 1]] - p[e[i]])
                            .cross(p[e[i + 2]] - p[e[i]])
                            .dot(p[e[i + 3]] - p[e[i]]);
      ++(six > 0.0f ? up : down);
      EXPECT_GT(std::abs(six), 1e-7f);
    }
    EXPECT_EQ(std::min(up, down), 0);
    EXPECT_NEAR(soft->extent(), volume, volume * 0.5f);
    EXPECT_LT(offAtRest(*soft, *mesh), 1e-3f);
  }
}

TEST(PhSoftMesh, ARopeBendsRoundItsLine) {
  const auto stick = PhPrimitiveMesh3d::makeCylinderGeometry(0.05f, 2.0f);
  const auto soft = PhSoftMesh::make(*stick, Form::Rope, 21);
  ASSERT_TRUE(soft);
  ASSERT_EQ(soft->points().size(), 21u);
  EXPECT_NEAR(soft->extent(), 2.0f, 1e-3f);
  EXPECT_NEAR(soft->radius(), 0.05f, 0.01f);
  EXPECT_GT(soft->points().front().y(), soft->points().back().y());
  EXPECT_LT(offAtRest(*soft, *stick), 1e-3f);
  // In an arc its side stays as far from the line.
  std::vector<PhVector3f> points;
  for (int i = 0; i <= 20; ++i) {
    const float at = float(i) / 20.0f * 2.0f;
    points.push_back({std::sin(at), std::cos(at), 0.0f});
  }
  const auto drawn = soft->drawn(points);
  for (const auto &vertex : drawn->vertices()) {
    const float away =
        std::hypot(std::hypot(vertex.position.x(), vertex.position.y()) - 1.0f,
                   vertex.position.z());
    EXPECT_LT(away, 0.056f);
  }
}

TEST(PhSoftMesh, ThereIsNoneOfNothing) {
  EXPECT_FALSE(PhSoftMesh::make(PhMesh3d(), Form::Sheet, 100));
  PhMesh3d lines = *PhPrimitiveMesh3d::makeBoxGeometry(1, 1, 1);
  lines.setTopology(PhMesh3d::Topology::Lines);
  EXPECT_FALSE(PhSoftMesh::make(lines, Form::Sheet, 100));
}

TEST(PhSoftMesh, TellsHowLongItTakes) {
  const auto ball = PhPrimitiveMesh3d::makeSphereGeometry(0.5f, 400, 200);
  using Clock = std::chrono::steady_clock;
  const auto from = Clock::now();
  const auto soft = PhSoftMesh::make(*ball, Form::Sheet, 600);
  const auto made = Clock::now();
  ASSERT_TRUE(soft);
  std::vector<PhMesh3d::Vertex> out;
  for (int i = 0; i < 10; ++i)
    soft->place(soft->points(), out);
  const auto placed = Clock::now();
  const auto ms = [](auto time) {
    return std::chrono::duration<double, std::milli>(time).count();
  };
  std::printf("%zu vertices: made in %.1f ms, placed in %.2f ms\n", out.size(),
              ms(made - from), ms(placed - made) / 10.0);
}
