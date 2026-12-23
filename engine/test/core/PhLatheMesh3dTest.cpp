#include <core/PhLatheMesh3d.hpp>
#include <math/PhSplinePath3d.hpp>

#include <cmath>
#include <map>
#include <numbers>
#include <tuple>
#include <vector>

#include <gtest/gtest.h>

// A line turned round the Y axis: closed, wound out, and as large as it is
// drawn, whichever way that was.
namespace {

PhSplinePath3d pathOf(std::vector<PhVector2f> points, bool corners = true,
                      bool closed = false) {
  PhSplineShape3d shape;
  shape.closed = closed;
  for (const PhVector2f &at : points) {
    PhSplinePoint3d point;
    point.position = {at.x(), at.y(), 0.0f};
    point.corner = corners;
    shape.points.push_back(point);
  }
  return PhSplinePath3d(shape);
}

struct Read {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  explicit Read(const PhMesh3d &mesh) {
    const auto *v =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh.vertexData().data());
    const auto *i = reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    vertices.assign(v, v + mesh.vertexCount());
    indices.assign(i, i + mesh.indexCount());
  }
  double volume() const {
    double sum = 0.0;
    for (size_t i = 0; i < indices.size(); i += 3)
      sum += vertices[indices[i]].position.dot(
                 vertices[indices[i + 1]].position.cross(
                     vertices[indices[i + 2]].position)) /
             6.0;
    return sum;
  }
  // Sides of triangles that no other one meets the other way round.
  int openEdges() const {
    using Point = std::tuple<long, long, long>;
    std::map<std::pair<Point, Point>, int> edges;
    const auto at = [&](uint32_t index) {
      const PhVector3f &p = vertices[index].position;
      return Point{std::lround(p.x() * 1e5), std::lround(p.y() * 1e5),
                   std::lround(p.z() * 1e5)};
    };
    for (size_t i = 0; i < indices.size(); i += 3)
      for (int k = 0; k < 3; ++k) {
        const Point a = at(indices[i + k]), b = at(indices[i + (k + 1) % 3]);
        if (a == b)
          continue;
        ++edges[{a, b}];
        --edges[{b, a}];
      }
    int open = 0;
    for (const auto &[edge, count] : edges)
      open += count != 0;
    return open;
  }
  // Triangles that face another way than their vertices say, or are none.
  int wrong() const {
    int count = 0;
    for (size_t i = 0; i < indices.size(); i += 3) {
      const auto &a = vertices[indices[i]], &b = vertices[indices[i + 1]],
                 &c = vertices[indices[i + 2]];
      const PhVector3f normal =
          (b.position - a.position).cross(c.position - a.position);
      const bool same = normal.dot(a.normal) > 0.0f &&
                        normal.dot(b.normal) > 0.0f &&
                        normal.dot(c.normal) > 0.0f;
      count += !same;
    }
    for (const auto &vertex : vertices)
      count += !(std::abs(vertex.normal.norm() - 1.0f) < 1e-3f);
    return count;
  }
};

// Of a circle in as many sides, against a whole one.
double roundness(int sides) {
  const double angle = 2.0 * std::numbers::pi / sides;
  return std::sin(angle) / angle;
}
constexpr double kPi = std::numbers::pi;

} // namespace

TEST(PhLatheMesh3d, ALineBesideTheAxisIsACylinderHoweverItIsDrawn) {
  const std::vector<PhVector2f> up{{0.5f, 0.0f}, {0.5f, 2.0f}};
  const std::vector<PhVector2f> down{{0.5f, 2.0f}, {0.5f, 0.0f}};
  for (const auto &points : {up, down}) {
    PhLatheShape3d shape;
    const Read made(*phLatheMesh(pathOf(points), shape));
    EXPECT_NEAR(made.volume(), kPi * 0.25 * 2.0 * roundness(48), 1e-4);
    EXPECT_EQ(made.openEdges(), 0);
    EXPECT_EQ(made.wrong(), 0);

    shape.solid = false;
    const Read sheet(*phLatheMesh(pathOf(points), shape));
    EXPECT_EQ(sheet.openEdges(), 2 * 2 * 48) << "round both ends, each way";
    EXPECT_EQ(sheet.wrong(), 0);
  }
}

TEST(PhLatheMesh3d, HalfACircleIsABallThatIsSmoothAtItsPoles) {
  std::vector<PhVector2f> points;
  for (int i = 0; i <= 12; ++i) {
    const double a = kPi * (i / 12.0 - 0.5);
    points.push_back({static_cast<float>(i % 12 ? std::cos(a) : 0.0),
                      static_cast<float>(std::sin(a))});
  }
  PhLatheShape3d shape;
  shape.sides = 96;
  shape.step = 0.02f;
  const Read made(*phLatheMesh(pathOf(points, false), shape));
  EXPECT_NEAR(made.volume(), 4.0 / 3.0 * kPi, 0.02);
  EXPECT_EQ(made.openEdges(), 0);
  EXPECT_EQ(made.wrong(), 0);
  for (const auto &vertex : made.vertices)
    ASSERT_GT(vertex.normal.dot(vertex.position.normalized()), 0.99f)
        << vertex.position.y();
}

TEST(PhLatheMesh3d, AClosedLineIsARing) {
  PhLatheShape3d shape;
  const std::vector<PhVector2f> box{
      {1.0f, 0.0f}, {1.5f, 0.0f}, {1.5f, 0.5f}, {1.0f, 0.5f}};
  const Read made(*phLatheMesh(pathOf(box, true, true), shape));
  EXPECT_NEAR(made.volume(), kPi * (2.25 - 1.0) * 0.5 * roundness(48), 1e-3);
  EXPECT_EQ(made.openEdges(), 0);
  EXPECT_EQ(made.wrong(), 0);

  std::vector<PhVector2f> circle;
  for (int i = 0; i < 12; ++i)
    circle.push_back({2.0f - 0.5f * std::cos(static_cast<float>(i * kPi / 6.0)),
                      0.5f * std::sin(static_cast<float>(i * kPi / 6.0))});
  const Read ring(*phLatheMesh(pathOf(circle, false, true), shape));
  EXPECT_NEAR(ring.volume(), 2.0 * kPi * kPi * 2.0 * 0.25, 0.1);
  EXPECT_EQ(ring.openEdges(), 0);
  EXPECT_EQ(ring.wrong(), 0);
  // No seam where the line begins.
  for (const auto &vertex : ring.vertices) {
    const PhVector3f middle =
        PhVector3f(vertex.position.x(), 0.0f, vertex.position.z())
            .normalized() *
        2.0f;
    ASSERT_GT(vertex.normal.dot((vertex.position - middle).normalized()),
              0.99f);
  }
}

TEST(PhLatheMesh3d, PartOfATurnIsShutWhereItIsCut) {
  // A goblet: in and out again, with edges and without.
  const std::vector<PhVector2f> points{{0.0f, 0.0f}, {0.6f, 0.0f}, {0.1f, 0.3f},
                                       {0.1f, 1.0f}, {0.7f, 1.6f}, {0.6f, 1.7f},
                                       {0.0f, 1.1f}};
  for (const bool corners : {true, false}) {
    const PhSplinePath3d path = pathOf(points, corners);
    PhLatheShape3d shape;
    const Read whole(*phLatheMesh(path, shape));
    EXPECT_EQ(whole.openEdges(), 0);
    for (const float turn : {30.0f, 90.0f, 270.0f, 359.0f}) {
      shape.turn = turn;
      shape.start = 20.0f;
      const auto mesh = phLatheMesh(path, shape, 1);
      const Read part(*mesh);
      EXPECT_EQ(part.openEdges(), 0) << turn;
      EXPECT_EQ(part.wrong(), 0) << turn;
      EXPECT_NEAR(part.volume(), whole.volume() * turn / 360.0,
                  whole.volume() * 0.01);
      ASSERT_EQ(mesh->subMeshes().size(), 2u);
      EXPECT_EQ(mesh->subMeshes()[1].materialSlotIndex, 1u);
      EXPECT_EQ(phLatheMesh(path, shape)->subMeshes().size(), 1u);
    }
  }
}

TEST(PhLatheMesh3d, ThePictureGoesOnceRoundFromLeftToRight) {
  PhLatheShape3d shape;
  shape.start = -100.0f;
  shape.turn = 20.0f; // about -Z, which is where it is seen from
  shape.solid = false;
  const Read made(*phLatheMesh(pathOf({{1.0f, 0.0f}, {1.0f, 1.0f}}), shape));
  for (const auto &a : made.vertices)
    for (const auto &b : made.vertices) {
      if (a.position.x() < b.position.x() - 1e-4f)
        EXPECT_LT(a.texCoord.x(), b.texCoord.x());
      if (a.position.y() < b.position.y() - 1e-4f)
        EXPECT_GT(a.texCoord.y(), b.texCoord.y());
    }
}

TEST(PhLatheMesh3d, ThereIsNothingOfALineOnTheAxisNorTooMuchOfALongOne) {
  PhLatheShape3d shape;
  EXPECT_FALSE(
      phLatheMesh(pathOf({{0.0f, 0.0f}, {0.0f, 1.0f}}), shape)->isValid());
  const PhSplinePath3d path = pathOf({{1.0f, 0.0f}, {1.0f, 100.0f}});
  shape.turn = 0.0f;
  EXPECT_FALSE(phLatheMesh(path, shape)->isValid());
  EXPECT_FALSE(phLatheMesh(pathOf({}), PhLatheShape3d{})->isValid());
  shape.turn = 360.0f;
  shape.sides = 1024;
  shape.step = 0.001f;
  float used = 0.0f;
  const auto mesh = phLatheMesh(path, shape, 0, &used);
  EXPECT_GT(used, 0.05f);
  EXPECT_LT(mesh->indexCount() / 3, 2'010'000u);
}
