#include <core/PhMesh3d.hpp>
#include <core/PhTubeMesh3d.hpp>
#include <math/PhSpline.hpp>
#include <math/PhSplinePath3d.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <map>
#include <numbers>
#include <tuple>
#include <utility>

#include <gtest/gtest.h>

namespace {
PhSpline2f makeSpline(PhSplineInterpolation interp) {
  PhSpline2f s;
  s.setInterpolation(interp);
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 2.0f));
  s.addPoint(PhVector2f(2.0f, -1.0f));
  s.addPoint(PhVector2f(3.0f, 0.0f));
  return s;
}

void expectVecNear(const PhVector2f &a, const PhVector2f &b,
                   float eps = 1e-4f) {
  EXPECT_NEAR(a.x(), b.x(), eps);
  EXPECT_NEAR(a.y(), b.y(), eps);
}
} // namespace

TEST(PhSplineTest, SegmentCount) {
  EXPECT_EQ(makeSpline(PhSplineInterpolation::Linear).segmentCount(), 3);
  PhSpline2f closed = makeSpline(PhSplineInterpolation::Linear);
  closed.setClosed(true);
  EXPECT_EQ(closed.segmentCount(), 4);
}

// Every interpolating method must pass through its control points at the
// segment endpoints.
TEST(PhSplineTest, PassesThroughKnots) {
  for (auto interp :
       {PhSplineInterpolation::Linear, PhSplineInterpolation::Bezier,
        PhSplineInterpolation::CatmullRom}) {
    PhSpline2f s = makeSpline(interp);
    for (int seg = 0; seg < s.segmentCount(); ++seg) {
      expectVecNear(s.evaluateSegment(seg, 0.0f), s.knots()[seg].position);
      expectVecNear(s.evaluateSegment(seg, 1.0f), s.knots()[seg + 1].position);
    }
  }
}

TEST(PhSplineTest, LinearMidpoint) {
  PhSpline2f s = makeSpline(PhSplineInterpolation::Linear);
  expectVecNear(s.evaluateSegment(0, 0.5f), PhVector2f(0.5f, 1.0f));
}

TEST(PhSplineTest, SampleCount) {
  PhSpline2f s = makeSpline(PhSplineInterpolation::CatmullRom);
  EXPECT_EQ(s.sample(8).size(), static_cast<size_t>(3 * 8 + 1));
}

// Switching Catmull-Rom -> Bezier bakes the tangents into handles, so the
// evaluated curve must be unchanged.
TEST(PhSplineTest, InterpolationSwitchPreservesShape) {
  PhSpline2f catmull = makeSpline(PhSplineInterpolation::CatmullRom);
  PhSpline2f bezier = catmull;
  bezier.setInterpolation(PhSplineInterpolation::Bezier);
  for (int i = 0; i <= 30; ++i) {
    const float t = static_cast<float>(i) / 30.0f;
    expectVecNear(catmull.evaluate(t), bezier.evaluate(t), 1e-3f);
  }
}

// Every curve can be given handles without a change to where it goes.
TEST(PhSplineTest, ToBezierPreservesEveryShape) {
  for (const bool closed : {false, true})
    for (auto interp :
         {PhSplineInterpolation::Bezier, PhSplineInterpolation::CatmullRom,
          PhSplineInterpolation::Monotone}) {
      PhSpline2f s = makeSpline(interp);
      s.setClosed(closed);
      PhSpline2f bezier = s;
      bezier.toBezier();
      EXPECT_EQ(bezier.interpolation(), PhSplineInterpolation::Bezier);
      for (int i = 0; i <= 40; ++i) {
        const float t = static_cast<float>(i) / 40.0f;
        expectVecNear(bezier.evaluate(t), s.evaluate(t), 1e-3f);
      }
    }
  // Straight ones are, and without the handles they may have had before.
  PhSpline2f s = makeSpline(PhSplineInterpolation::Bezier);
  s.setSmooth(1, true);
  s.setInterpolation(PhSplineInterpolation::Linear);
  s.toBezier();
  for (const auto &knot : s.knots()) {
    expectVecNear(knot.inTangent, PhVector2f(0.0f, 0.0f));
    expectVecNear(knot.outTangent, PhVector2f(0.0f, 0.0f));
  }
}

TEST(PhSplineTest, ASplitSegmentGoesWhereItWent) {
  PhSpline2f s = makeSpline(PhSplineInterpolation::CatmullRom);
  s.setClosed(true);
  s.toBezier();
  const float cut = 0.3f;
  for (int seg = 0; seg < s.segmentCount(); ++seg) {
    PhSpline2f split = s;
    split.splitSegment(seg, cut);
    ASSERT_EQ(split.knotCount(), s.knotCount() + 1);
    EXPECT_TRUE(split.isSmooth(seg + 1));
    for (int i = 0; i <= 10; ++i) {
      const float t = static_cast<float>(i) / 10.0f;
      expectVecNear(split.evaluateSegment(seg, t),
                    s.evaluateSegment(seg, t * cut), 1e-3f);
      expectVecNear(split.evaluateSegment(seg + 1, t),
                    s.evaluateSegment(seg, cut + t * (1.0f - cut)), 1e-3f);
    }
  }
  s.splitSegment(-1, 0.5f);
  s.splitSegment(4, 0.5f);
  EXPECT_EQ(s.knotCount(), 4u) << "no such segments";

  // A straight one becomes two, not curves that look like them.
  PhSpline2f straight = makeSpline(PhSplineInterpolation::Linear);
  straight.toBezier();
  straight.splitSegment(0, 0.5f);
  expectVecNear(straight.knots()[1].position, PhVector2f(0.5f, 1.0f));
  EXPECT_EQ(straight.knots()[1].outTangent.norm(), 0.0f);
}

TEST(PhSplineTest, AKnotIsSmoothOrACorner) {
  PhSpline2f s = makeSpline(PhSplineInterpolation::Linear);
  EXPECT_FALSE(s.isSmooth(1));
  s.setSmooth(1, true);
  EXPECT_EQ(s.interpolation(), PhSplineInterpolation::Bezier);
  EXPECT_TRUE(s.isSmooth(1));
  EXPECT_FALSE(s.isSmooth(2)) << "only the one";
  s.setSmooth(1, false);
  EXPECT_FALSE(s.isSmooth(1));
  EXPECT_FALSE(s.isSmooth(-1));
  EXPECT_FALSE(s.isSmooth(9));
}

// Monotone cubic must not overshoot: on monotonically increasing data the
// interpolated curve stays monotone (no wiggle), unlike Catmull-Rom.
TEST(PhSplineTest, MonotoneNoOvershoot) {
  PhSpline2f s;
  s.setInterpolation(PhSplineInterpolation::Monotone);
  // y increases monotonically but with a sharp step that makes Catmull-Rom
  // overshoot below the previous value.
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 0.0f));
  s.addPoint(PhVector2f(2.0f, 1.0f));
  s.addPoint(PhVector2f(3.0f, 1.0f));

  float prevY = -1.0f;
  for (int i = 0; i <= 200; ++i) {
    const float y = s.evaluate(static_cast<float>(i) / 200.0f).y();
    EXPECT_GE(y, prevY - 1e-4f); // non-decreasing
    EXPECT_LE(y, 1.0f + 1e-4f);  // never exceeds the data range
    EXPECT_GE(y, -1e-4f);
    prevY = y;
  }
}

TEST(PhSplineTest, MonotonePassesThroughKnots) {
  PhSpline2f s;
  s.setInterpolation(PhSplineInterpolation::Monotone);
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 2.0f));
  s.addPoint(PhVector2f(2.0f, 3.0f));
  for (int seg = 0; seg < s.segmentCount(); ++seg) {
    expectVecNear(s.evaluateSegment(seg, 0.0f), s.knots()[seg].position);
    expectVecNear(s.evaluateSegment(seg, 1.0f), s.knots()[seg + 1].position);
  }
}

TEST(PhSplineTest, ClosedMonotoneJoinsPeriodicallyWithoutOvershoot) {
  PhSpline2f s;
  s.setInterpolation(PhSplineInterpolation::Monotone);
  s.setClosed(true);
  s.addPoint(PhVector2f(0.0f, 0.0f));
  s.addPoint(PhVector2f(1.0f, 2.0f));
  s.addPoint(PhVector2f(3.0f, 1.0f));

  const int closingSegment = s.segmentCount() - 1;
  expectVecNear(s.tangentSegment(closingSegment, 1.0f),
                s.tangentSegment(0, 0.0f));

  for (int segment = 0; segment < s.segmentCount(); ++segment) {
    const PhVector2f &a = s.knots()[segment].position;
    const PhVector2f &b = s.knots()[(segment + 1) % s.knotCount()].position;
    for (int i = 0; i <= 100; ++i) {
      const PhVector2f p =
          s.evaluateSegment(segment, static_cast<float>(i) / 100.0f);
      EXPECT_GE(p.x(), std::min(a.x(), b.x()) - 1e-4f);
      EXPECT_LE(p.x(), std::max(a.x(), b.x()) + 1e-4f);
      EXPECT_GE(p.y(), std::min(a.y(), b.y()) - 1e-4f);
      EXPECT_LE(p.y(), std::max(a.y(), b.y()) + 1e-4f);
    }
  }
}

TEST(PhSplineTest, EmptyAndSingle) {
  PhSpline2f empty;
  EXPECT_EQ(empty.segmentCount(), 0);
  EXPECT_TRUE(empty.sample(4).empty());

  PhSpline2f single;
  single.addPoint(PhVector2f(5.0f, 7.0f));
  EXPECT_EQ(single.segmentCount(), 0);
  expectVecNear(single.evaluate(0.5f), PhVector2f(5.0f, 7.0f));
}

// ── A path, measured ─────────────────────────────────────────────────────────

namespace {

constexpr float kPi = std::numbers::pi_v<float>;

PhSplineShape3d through(std::initializer_list<PhVector3f> points,
                        bool closed = false, bool upright = true) {
  PhSplineShape3d shape;
  shape.closed = closed;
  shape.upright = upright;
  for (const PhVector3f &position : points)
    shape.points.push_back({position});
  return shape;
}
PhSplineShape3d cornered(PhSplineShape3d shape) {
  for (auto &point : shape.points)
    point.corner = true;
  return shape;
}
float apart(const PhVector3f &a, const PhVector3f &b) { return (a - b).norm(); }

void expectSquare(const PhSplinePlace3d &place) {
  EXPECT_NEAR(place.front.norm(), 1.0f, 1e-4f);
  EXPECT_NEAR(place.up.norm(), 1.0f, 1e-4f);
  EXPECT_NEAR(place.up.dot(place.front), 0.0f, 1e-4f);
  EXPECT_LT(apart(place.up.cross(place.front), place.right), 1e-4f);
}

// How much is inside a mesh; as much as nothing where it is inside out.
float volumeOf(const PhMesh3d &mesh) {
  const auto vertices = mesh.vertices();
  const auto *index =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  float volume = 0.0f;
  for (uint32_t i = 0; i + 2 < mesh.indexCount(); i += 3)
    volume += vertices[index[i]].position.dot(
                  vertices[index[i + 1]].position.cross(
                      vertices[index[i + 2]].position)) /
              6.0f;
  return volume;
}
// Whether each edge has a triangle on both sides, by where it is.
bool isShut(const PhMesh3d &mesh) {
  using Place = std::tuple<long, long, long>;
  const auto placeOf = [](const PhVector3f &p) {
    return Place(std::lround(p.x() * 2e3f), std::lround(p.y() * 2e3f),
                 std::lround(p.z() * 2e3f));
  };
  const auto vertices = mesh.vertices();
  const auto *index =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  std::map<std::pair<Place, Place>, int> edges;
  for (uint32_t i = 0; i + 2 < mesh.indexCount(); i += 3)
    for (int k = 0; k < 3; ++k) {
      const Place a = placeOf(vertices[index[i + k]].position);
      const Place b = placeOf(vertices[index[i + (k + 1) % 3]].position);
      if (a == b)
        continue;
      ++edges[{a, b}];
      --edges[{b, a}];
    }
  return std::ranges::all_of(edges,
                             [](const auto &edge) { return edge.second == 0; });
}
// The area of a polygon of so many sides in a circle.
float areaOf(float radius, int sides) {
  return 0.5f * float(sides) * radius * radius *
         std::sin(2.0f * kPi / float(sides));
}

} // namespace

TEST(PhSplinePath3d, GoesThroughItsPointsAndEvenlyBetweenThem) {
  const auto shape =
      through({{0, 0, 0}, {0.2f, 0, 1}, {5, 1, 1}, {5, 1, 1.3f}, {-3, 2, 6}});
  const PhSplinePath3d path(shape);
  ASSERT_TRUE(path.isValid());
  EXPECT_TRUE(path.corners().empty());
  for (const auto &point : shape.points) {
    float nearest = 1e9f;
    for (int i = 0; i <= 20000; ++i)
      nearest = std::min(
          nearest, apart(path.at(path.length() * float(i) / 20000.0f).position,
                         point.position));
    EXPECT_LT(nearest, 2e-3f);
  }
  const float step = path.length() / 1000.0f;
  for (int i = 0; i < 1000; ++i) {
    const auto here = path.at(step * float(i));
    const auto next = path.at(step * float(i + 1));
    EXPECT_NEAR(apart(here.position, next.position), step, step * 0.02f) << i;
    EXPECT_GT(here.front.dot(next.front), 0.9f) << i;
    expectSquare(here);
  }
}

// A camera on it would else jerk as it goes over a point.
TEST(PhSplinePath3d, TurnsNoFasterAllAtOnceAtItsPoints) {
  const std::initializer_list<PhVector3f> points = {
      {0, 0, 0}, {3, 1, 6}, {-2, 0.5f, 11}, {4, 2, 15}, {1, 1, 24}};
  for (const bool closed : {false, true}) {
    const PhSplinePath3d path(through(points, closed));
    // The bend at a place: how much the way turns, for each metre.
    const auto bendAt = [&](float distance) {
      constexpr float kApart = 0.005f;
      const PhVector3f turned =
          path.at(distance + kApart).front - path.at(distance - kApart).front;
      return PhVector3f(turned / (2.0f * kApart));
    };
    float most = 0.0f, jump = 0.0f;
    const int steps = static_cast<int>(path.length() / 0.01f);
    PhVector3f last = bendAt(0.02f);
    for (int i = 3; i < steps - 2; ++i) {
      const PhVector3f bend = bendAt(0.01f * float(i));
      most = std::max(most, bend.norm());
      jump = std::max(jump, apart(bend, last));
      last = bend;
    }
    EXPECT_LT(jump, most * 0.1f) << closed;
  }
}

TEST(PhSplinePath3d, IsStraightWhereItsPointsAre) {
  const PhSplinePath3d path(through({{0, 0, 0}, {0, 0, 1}, {0, 0, 10}}));
  EXPECT_NEAR(path.length(), 10.0f, 1e-4f);
  const auto place = path.at(4.0f);
  EXPECT_LT(apart(place.position, {0, 0, 4}), 1e-3f);
  EXPECT_LT(apart(place.front, {0, 0, 1}), 1e-4f);
  EXPECT_LT(apart(place.up, {0, 1, 0}), 1e-4f);
  EXPECT_LT(apart(place.right, {1, 0, 0}), 1e-4f);
  // Not over its ends.
  EXPECT_LT(apart(path.at(-1.0f).position, {0, 0, 0}), 1e-5f);
  EXPECT_LT(apart(path.at(99.0f).position, {0, 0, 10}), 1e-5f);
}

TEST(PhSplinePath3d, AClosedOneComesRoundToHowItBegan) {
  for (const bool upright : {true, false}) {
    // Up and down on the way, so that a frame carried along is turned by it.
    const PhSplinePath3d path(through(
        {{2, 0, 0}, {0, 1, 2}, {-2, 0, 0}, {0, 2, -2}, {1, 3, -1}}, true,
        upright));
    const auto first = path.at(0.0f), last = path.at(path.length(), true);
    EXPECT_LT(apart(first.position, last.position), 1e-4f);
    EXPECT_LT(apart(first.front, last.front), 1e-3f);
    EXPECT_LT(apart(first.up, last.up), 1e-3f) << upright;
    for (int i = 0; i < 500; ++i) {
      const auto a = path.at(path.length() * float(i) / 500.0f);
      const auto b = path.at(path.length() * float(i + 1) / 500.0f, true);
      EXPECT_LT(apart(a.up, b.up), 0.15f) << upright << " " << i;
    }
  }
}

TEST(PhSplinePath3d, TurnsAtOnceAtACorner) {
  auto shape = through({{0, 0, 0}, {0, 0, 2}, {3, 0, 2}, {3, 0, 0}});
  shape.points[1].corner = true;
  const PhSplinePath3d path(shape);
  ASSERT_EQ(path.corners().size(), 1u);
  EXPECT_NEAR(path.corners()[0], 2.0f, 1e-4f);
  EXPECT_LT(apart(path.at(2.0f, true).front, {0, 0, 1}), 1e-3f);
  EXPECT_GT(path.at(2.0f).front.x(), 0.7f);

  const PhSplinePath3d square(
      cornered(through({{0, 0, 0}, {0, 0, 1}, {1, 0, 1}, {1, 0, 0}}, true)));
  EXPECT_NEAR(square.length(), 4.0f, 1e-4f);
  EXPECT_EQ(square.corners().size(), 4u);
  EXPECT_LT(apart(square.at(2.5f).position, {1, 0, 0.5f}), 1e-4f);
}

TEST(PhSplinePath3d, StandsUpAsItsPointsDoOrAsItGoes) {
  // A loop in the air, over the top.
  const auto loop = [](bool upright) {
    return PhSplinePath3d(through(
        {{0, 0, -3}, {0, 0, 0}, {0, 1, 1}, {0, 2, 0}, {0, 1, -1}, {0, 0, 0.1f}},
        false, upright));
  };
  const auto top = [](const PhSplinePath3d &path) {
    PhSplinePlace3d highest = path.at(0.0f);
    for (int i = 0; i <= 1000; ++i) {
      const auto place = path.at(path.length() * float(i) / 1000.0f);
      if (place.position.y() > highest.position.y())
        highest = place;
    }
    return highest;
  };
  EXPECT_GT(top(loop(true)).up.y(), 0.99f);
  EXPECT_LT(top(loop(false)).up.y(), -0.99f);

  // Straight up there is still a way that is up.
  for (const bool upright : {true, false}) {
    const PhSplinePath3d mast(through({{0, 0, 0}, {0, 5, 0}}, false, upright));
    expectSquare(mast.at(2.0f));
    EXPECT_LT(apart(mast.at(1.0f).up, mast.at(4.0f).up), 1e-4f);
  }
  // Leaning over from one point to the next.
  auto leaning = through({{0, 0, 0}, {0, 0, 4}});
  leaning.points[1].up = {1.0f, 0.0f, 0.0f};
  const PhSplinePath3d path(leaning);
  EXPECT_LT(apart(path.at(0.0f).up, {0, 1, 0}), 1e-4f);
  EXPECT_NEAR(path.at(2.0f).up.x(), path.at(2.0f).up.y(), 1e-3f);
  EXPECT_LT(apart(path.at(4.0f).up, {1, 0, 0}), 1e-4f);
}

TEST(PhSplinePath3d, IsNoneWithoutTwoPlaces) {
  EXPECT_FALSE(PhSplinePath3d(through({})).isValid());
  EXPECT_FALSE(PhSplinePath3d(through({{1, 2, 3}}, true)).isValid());
  EXPECT_FALSE(PhSplinePath3d(through({{1, 2, 3}, {1, 2, 3}})).isValid());
  // Two in one place among others are one.
  const PhSplinePath3d path(
      through({{0, 0, 0}, {0, 0, 1}, {0, 0, 1}, {0, 0, 2}}));
  EXPECT_NEAR(path.length(), 2.0f, 1e-4f);
  expectSquare(path.at(1.0f));
  // There and back.
  const PhSplinePath3d back(through({{0, 0, 0}, {0, 0, 2}}, true));
  EXPECT_NEAR(back.length(), 4.0f, 1e-3f);
  EXPECT_LT(apart(back.at(3.0f).position, {0, 0, 1}), 0.01f);
  expectSquare(back.at(2.0f));
}

// ── A tube round it ──────────────────────────────────────────────────────────

TEST(PhTubeMesh3d, IsShutAndAsThickAsItSays) {
  const PhTubeShape3d tube{.radius = 0.25f, .sides = 12, .step = 0.5f};
  const auto mesh =
      phTubeMesh(PhSplinePath3d(through({{0, 0, 0}, {0, 0, 4}})), tube);
  EXPECT_TRUE(isShut(*mesh));
  EXPECT_NEAR(volumeOf(*mesh), areaOf(0.25f, 12) * 4.0f, 1e-3f);
  EXPECT_NEAR(mesh->localBounds().max.x(), 0.25f, 1e-5f);
  EXPECT_NEAR(mesh->localBounds().max.z(), 4.0f, 1e-5f);
  for (const auto &vertex : mesh->vertices()) {
    EXPECT_NEAR(vertex.normal.norm(), 1.0f, 1e-4f);
    // Outwards, on its side or an end.
    const PhVector3f middle(0.0f, 0.0f, 2.0f);
    EXPECT_GE(vertex.normal.dot(vertex.position - middle), 0.0f);
  }
}

TEST(PhTubeMesh3d, IsCutOnTheSlantAtACorner) {
  const PhTubeShape3d tube{.radius = 0.2f, .sides = 16, .step = 0.05f};
  const auto open = phTubeMesh(
      PhSplinePath3d(cornered(through({{0, 0, 0}, {0, 0, 3}, {3, 0, 3}}))),
      tube);
  EXPECT_TRUE(isShut(*open));
  // What the corner adds outside it takes inside.
  EXPECT_NEAR(volumeOf(*open), areaOf(0.2f, 16) * 6.0f, 2e-3f);
  EXPECT_NEAR(open->localBounds().max.z(), 3.2f, 1e-3f);
  EXPECT_NEAR(open->localBounds().min.x(), -0.2f, 1e-3f);

  const auto frame = phTubeMesh(
      PhSplinePath3d(cornered(
          through({{0, 0, 0}, {0, 0, 2}, {2, 0, 2}, {2, 0, 0}}, true))),
      tube);
  EXPECT_TRUE(isShut(*frame));
  EXPECT_NEAR(volumeOf(*frame), areaOf(0.2f, 16) * 8.0f, 3e-3f);
}

TEST(PhTubeMesh3d, IsJoinedWhereItsPathIsClosed) {
  for (const bool upright : {true, false}) {
    const PhSplinePath3d path(through(
        {{2, 0, 0}, {0, 1, 2}, {-2, 0, 0}, {0, 2, -2}}, true, upright));
    const PhTubeShape3d tube{.radius = 0.1f, .sides = 12, .step = 0.05f};
    const auto mesh = phTubeMesh(path, tube);
    EXPECT_TRUE(isShut(*mesh)) << upright;
    EXPECT_NEAR(volumeOf(*mesh), areaOf(0.1f, 12) * path.length(), 2e-3f);
  }
}

TEST(PhTubeMesh3d, IsNotWrungWhereAnUprightPathGoesStraightUp) {
  // Past straight up, up is on the other side at once.
  auto round = through({{-3, 0.5f, 0},
                        {-3, 2.5f, 0},
                        {0, 2.5f, 0},
                        {0.4f, 1.4f, -0.6f},
                        {-1.2f, 0.5f, 0.5f}},
                       true);
  auto cut = round;
  cut.points[1].corner = cut.points[2].corner = true;
  const auto loop = through(
      {{0, 0, -3}, {0, 0, 0}, {0, 1, 1}, {0, 2, 0}, {0, 1, -1}, {0, 0, 0.1f}});
  for (const auto &shape : {round, cut, loop}) {
    const PhSplinePath3d path(shape);
    const PhTubeShape3d tube{.radius = 0.12f, .sides = 24, .step = 0.05f};
    const auto mesh = phTubeMesh(path, tube);
    if (path.corners().empty())
      EXPECT_TRUE(isShut(*mesh));
    EXPECT_NEAR(volumeOf(*mesh) / (areaOf(0.12f, 24) * path.length()), 1.0f,
                0.01f);
    // Between two rings its side goes the way it is lit.
    const auto vertices = mesh->vertices();
    const auto *index =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    float worst = 1.0f;
    for (uint32_t i = 0; i + 2 < mesh->indexCount(); i += 3) {
      const auto &a = vertices[index[i]], &b = vertices[index[i + 1]],
                 &c = vertices[index[i + 2]];
      const PhVector3f way =
          (b.position - a.position).cross(c.position - a.position);
      if (way.norm() > 1e-7f)
        worst = std::min(worst, way.dot(a.normal) / way.norm());
    }
    EXPECT_GT(worst, 0.9f);
    EXPECT_NEAR(volumeOf(*phTubeMesh(
                    path, {.radius = 0.12f, .sides = 4, .step = 0.05f})) /
                    (areaOf(0.12f, 4) * path.length()),
                1.0f, 0.01f);
  }
}

TEST(PhTubeMesh3d, IsTwistedAsItsPointsAre) {
  auto shape = through({{0, 0, 0}, {0, 0, 4}});
  shape.points[1].up = {1.0f, 0.0f, 0.0f};
  const auto mesh = phTubeMesh(PhSplinePath3d(shape),
                               {.radius = 1.0f, .sides = 4, .step = 0.1f});
  // The first side of a ring is to the right: here +X, there down.
  EXPECT_LT(apart(mesh->vertices()[0].position, {1, 0, 0}), 1e-3f);
  bool found = false;
  for (const auto &vertex : mesh->vertices())
    found = found || (vertex.texCoord.y() > 3.99f &&
                      vertex.texCoord.x() == 0.0f &&
                      apart(vertex.position, {0, -1, 4}) < 1e-3f);
  EXPECT_TRUE(found);
}
TEST(PhTubeMesh3d, GrowsAlongItsPathAndItsPictureStays) {
  const PhSplinePath3d path(through({{0, 0, 0}, {0, 0, 10}}));
  PhTubeShape3d tube{.radius = 0.5f, .sides = 8, .step = 1.0f};
  tube.from = 0.2f;
  tube.to = 0.55f;
  const auto part = phTubeMesh(path, tube);
  EXPECT_NEAR(part->localBounds().min.z(), 2.0f, 1e-4f);
  EXPECT_NEAR(part->localBounds().max.z(), 5.5f, 1e-4f);
  EXPECT_NEAR(part->vertices()[0].texCoord.y(), 2.0f, 1e-4f);
  EXPECT_TRUE(isShut(*part));
  tube.capped = false;
  EXPECT_FALSE(isShut(*phTubeMesh(path, tube)));
  tube.to = 0.2f;
  EXPECT_FALSE(phTubeMesh(path, tube)->isValid());
  EXPECT_FALSE(phTubeMesh(PhSplinePath3d({}), {})->isValid());

  // No more of it than can be drawn.
  float used = 0.0f;
  const auto most =
      phTubeMesh(path, {.radius = 0.5f, .sides = 256, .step = 1e-5f}, &used);
  EXPECT_LE(most->indexCount() / 3, 2'010'000u);
  EXPECT_GT(used, 1e-5f);
}

TEST(PhTubeMesh3d, IsAsThickAtEachPointAsThatIsLarge) {
  auto shape = through({{0, 0, 0}, {0, 0, 2}});
  shape.points[1].size = 0.0f;
  const auto cone = phTubeMesh(PhSplinePath3d(shape),
                               {.radius = 1.0f, .sides = 32, .step = 0.1f});
  EXPECT_TRUE(isShut(*cone));
  EXPECT_NEAR(volumeOf(*cone), areaOf(1.0f, 32) * 2.0f / 3.0f, 0.01f);
  // Its side leans as a cone's does: one up for two along.
  const PhVector3f normal = cone->vertices()[0].normal;
  EXPECT_NEAR(normal.z() / std::hypot(normal.x(), normal.y()), 0.5f, 1e-3f);
}
