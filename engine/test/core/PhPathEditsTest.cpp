#include <core/PhPathEdits.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

// Paths made of other paths.
namespace {

using namespace PhPathEdits;
using Join = PhOutlines::Pen::Join;
using Step = PhVectorPath::Step;

constexpr float kPi = std::numbers::pi_v<float>;

std::vector<PhVectorPath::Line> linesOf(const PhVectorPath &path) {
  return path.lines(PhVectorTransforms::kIdentity, 0.001f);
}
float lengthOf(const PhVectorPath &path) {
  float sum = 0.0f;
  for (const auto &line : linesOf(path)) {
    for (size_t i = 1; i < line.points.size(); ++i)
      sum += PhVector2f(line.points[i] - line.points[i - 1]).norm();
    if (line.closed)
      sum += PhVector2f(line.points.front() - line.points.back()).norm();
  }
  return sum;
}
// Of what goes round to the left, less what goes to the right.
float areaOf(const PhVectorPath &path) {
  double sum = 0.0;
  for (const auto &line : linesOf(path))
    for (size_t i = 0; i < line.points.size(); ++i) {
      const PhVector2f &a = line.points[i],
                       &b = line.points[(i + 1) % line.points.size()];
      sum += (double(a.x()) * b.y() - double(b.x()) * a.y()) / 2.0;
    }
  return static_cast<float>(sum);
}
size_t count(const PhVectorPath &path, Step step) {
  return static_cast<size_t>(std::ranges::count(path.steps, step));
}
PhVectorPath circle(float radius) {
  return PhVectorPath::ellipse({0.0f, 0.0f}, {radius, radius});
}
PhVectorPath corner() {
  PhVectorPath path;
  path.moveTo({0.0f, 0.0f}).lineTo({100.0f, 0.0f}).lineTo({100.0f, 100.0f});
  return path;
}
PhVectorPath both(PhVectorPath one, const PhVectorPath &other) {
  append(one, other, PhVectorTransforms::kIdentity);
  return one;
}

void expectNear(const PhVector2f &a, const PhVector2f &b, float by) {
  EXPECT_NEAR(a.x(), b.x(), by);
  EXPECT_NEAR(a.y(), b.y(), by);
}

} // namespace

// ── Trimmed ──────────────────────────────────────────────────────────────────

TEST(PhPathEditsTest, APartOfALineIsAsLongAsItSays) {
  const PhVectorPath part = trimmed(corner(), 0.25f, 0.75f);
  EXPECT_EQ(part.steps, (std::vector{Step::Move, Step::Line, Step::Line}));
  expectNear(part.points[0], {50.0f, 0.0f}, 1e-3f);
  expectNear(part.points[1], {100.0f, 0.0f}, 1e-3f);
  expectNear(part.points[2], {100.0f, 50.0f}, 1e-3f);
}

TEST(PhPathEditsTest, APartOfACurveIsThatCurve) {
  const PhVectorPath whole = circle(100.0f);
  const PhVectorPath part = trimmed(whole, 0.1f, 0.6f);
  EXPECT_GT(count(part, Step::Cubic), 0u);
  EXPECT_EQ(count(part, Step::Line), 0u);
  EXPECT_EQ(count(part, Step::Close), 0u);
  EXPECT_NEAR(lengthOf(part), kPi * 100.0f, 0.2f);
  for (const auto &line : linesOf(part))
    for (const PhVector2f &p : line.points)
      EXPECT_NEAR(p.norm(), 100.0f, 0.05f);
  // From a tenth of the way round on.
  expectNear(part.points.front(),
             {100.0f * std::cos(0.2f * kPi), 100.0f * std::sin(0.2f * kPi)},
             0.1f);
}

TEST(PhPathEditsTest, GoesOnFromTheBeginning) {
  // One piece across where a closed one begins.
  const PhVectorPath across = trimmed(circle(100.0f), 0.75f, 1.25f);
  EXPECT_EQ(count(across, Step::Move), 1u);
  EXPECT_NEAR(lengthOf(across), kPi * 100.0f, 0.2f);
  // Two of one that is not closed.
  const PhVectorPath apart = trimmed(corner(), 0.75f, 1.25f);
  EXPECT_EQ(count(apart, Step::Move), 2u);
  EXPECT_NEAR(lengthOf(apart), 100.0f, 1e-2f);
  // Any number of times around, either way.
  const PhVectorPath same = trimmed(corner(), -2.25f, -1.75f);
  EXPECT_EQ(same.steps, apart.steps);
  for (size_t i = 0; i < same.points.size(); ++i)
    expectNear(same.points[i], apart.points[i], 1e-2f);
}

TEST(PhPathEditsTest, AllOfItAndNothingOfIt) {
  const PhVectorPath whole = circle(10.0f);
  EXPECT_EQ(trimmed(whole, 0.3f, 1.3f).points, whole.points);
  EXPECT_TRUE(trimmed(whole, 0.3f, 0.3f).steps.empty());
  EXPECT_TRUE(trimmed(whole, 0.5f, 0.3f).steps.empty());
  EXPECT_TRUE(trimmed(whole, std::numeric_limits<float>::quiet_NaN(), 1.0f)
                  .steps.empty());
  EXPECT_TRUE(trimmed({}, 0.0f, 0.5f).steps.empty());
}

TEST(PhPathEditsTest, EachOutlineOrAllOneAfterTheOther) {
  // One of 40 and one of 120 around.
  const PhVectorPath two =
      both(PhVectorPath::rect(0, 0, 10, 10), PhVectorPath::rect(50, 0, 30, 30));
  const PhVectorPath each = trimmed(two, 0.0f, 0.5f);
  EXPECT_EQ(count(each, Step::Move), 2u);
  EXPECT_NEAR(lengthOf(each), 80.0f, 1e-2f);
  // The first is whole, and stays closed.
  const PhVectorPath one = trimmed(two, 0.0f, 0.5f, false);
  EXPECT_EQ(count(one, Step::Move), 2u);
  EXPECT_EQ(count(one, Step::Close), 1u);
  EXPECT_NEAR(lengthOf(one), 80.0f, 1e-2f);
  // From the last one on, all of the first and what is left of it.
  const PhVectorPath on = trimmed(two, 0.75f, 1.5f, false);
  EXPECT_EQ(count(on, Step::Close), 1u);
  EXPECT_EQ(count(on, Step::Move), 2u);
  EXPECT_NEAR(lengthOf(on), 120.0f, 1e-2f);
}

// ── Rounded ──────────────────────────────────────────────────────────────────

TEST(PhPathEditsTest, ACornerIsPartOfACircle) {
  const PhVectorPath round = rounded(PhVectorPath::rect(0, 0, 100, 60), 20.0f);
  EXPECT_EQ(count(round, Step::Cubic), 4u);
  EXPECT_NEAR(areaOf(round), 6000.0f - (4.0f - kPi) * 400.0f, 0.5f);
  EXPECT_NEAR(lengthOf(round), 320.0f - 160.0f + 2.0f * kPi * 20.0f, 0.1f);
  // There is room for 30.
  const PhVectorPath most = rounded(PhVectorPath::rect(0, 0, 100, 60), 1000.0f);
  EXPECT_NEAR(areaOf(most), 6000.0f - (4.0f - kPi) * 900.0f, 1.0f);
}

// The radius is how much of each side goes: more than that of a circle where a
// corner is sharp, and the same for a right angle.
TEST(PhPathEditsTest, ACornerIsAsLongAsItSaysAlongItsSides) {
  const PhVectorPath rect = PhVectorPath::rect(0, 0, 100, 60);
  EXPECT_NEAR(areaOf(rounded(rect, 20.0f, true)), areaOf(rounded(rect, 20.0f)),
              0.5f);
  PhVectorPath sharp;
  sharp.moveTo({0.0f, 0.0f});
  sharp.lineTo({100.0f, 0.0f});
  sharp.lineTo({50.0f, 86.60254f});
  sharp.close();
  const auto begins = [](const PhVectorPath &path) {
    return path.points.front().x();
  };
  EXPECT_NEAR(begins(rounded(sharp, 10.0f, true)), 10.0f, 1e-2f);
  EXPECT_NEAR(begins(rounded(sharp, 10.0f)), 17.32f, 1e-2f);
}

TEST(PhPathEditsTest, WhatHasNoCornersStaysAsItIs) {
  const PhVectorPath whole = circle(50.0f);
  const PhVectorPath round = rounded(whole, 10.0f);
  EXPECT_NEAR(areaOf(round), areaOf(whole), 1e-2f);
  EXPECT_EQ(count(round, Step::Cubic), 4u);
  // Neither do the ends of a line, but its corner does.
  const PhVectorPath line = rounded(corner(), 20.0f);
  EXPECT_EQ(count(line, Step::Cubic), 1u);
  EXPECT_EQ(count(line, Step::Close), 0u);
  expectNear(line.points.front(), {0.0f, 0.0f}, 1e-4f);
  expectNear(line.points.back(), {100.0f, 100.0f}, 1e-4f);
}

TEST(PhPathEditsTest, ACornerBetweenCurvesIsRound) {
  // Half a circle and the line back.
  PhVectorPath half = trimmed(circle(100.0f), 0.0f, 0.5f);
  half.close();
  const PhVectorPath round = rounded(half, 15.0f);
  EXPECT_LT(areaOf(round), areaOf(half));
  EXPECT_GT(areaOf(round), areaOf(half) * 0.97f);
  // It turns nowhere at once.
  for (const auto &line : linesOf(round)) {
    const size_t n = line.points.size();
    for (size_t i = 0; i < n; ++i) {
      const PhVector2f in(line.points[(i + 1) % n] - line.points[i]);
      const PhVector2f out(line.points[(i + 2) % n] - line.points[(i + 1) % n]);
      if (in.norm() > 1e-3f && out.norm() > 1e-3f)
        EXPECT_GT(in.dot(out) / (in.norm() * out.norm()), 0.95f);
    }
  }
}

// ── Grown ────────────────────────────────────────────────────────────────────

TEST(PhPathEditsTest, IsAsMuchLargerEverywhere) {
  const PhVectorPath box = PhVectorPath::rect(0, 0, 100, 60);
  EXPECT_NEAR(areaOf(grown(box, 10, Join::Miter, 4, 0.01f)), 120.0f * 80.0f,
              0.1f);
  EXPECT_NEAR(areaOf(grown(box, 10, Join::Round, 4, 0.01f)),
              6000.0f + 3200.0f + kPi * 100.0f, 1.0f);
  EXPECT_NEAR(areaOf(grown(box, -10, Join::Miter, 4, 0.01f)), 80.0f * 40.0f,
              0.1f);
  // Nothing is left of it.
  EXPECT_TRUE(grown(box, -31, Join::Miter, 4, 0.01f).steps.empty());
  EXPECT_NEAR(areaOf(grown(circle(50), 25, Join::Round, 4, 0.01f)),
              kPi * 75.0f * 75.0f, 8.0f);
  EXPECT_NEAR(areaOf(grown(circle(50), -25, Join::Round, 4, 0.01f)),
              kPi * 25.0f * 25.0f, 4.0f);
}

TEST(PhPathEditsTest, AHoleBecomesSmallerAsTheShapeGrows) {
  PhVectorPath hole = PhVectorPath::rect(30, 30, 40, 40);
  std::ranges::reverse(hole.points);
  const PhVectorPath frame = both(PhVectorPath::rect(0, 0, 100, 100), hole);
  EXPECT_NEAR(areaOf(grown(frame, 5, Join::Miter, 4, 0.01f)),
              110.0f * 110.0f - 30.0f * 30.0f, 0.2f);
  EXPECT_NEAR(areaOf(grown(frame, -5, Join::Miter, 4, 0.01f)),
              90.0f * 90.0f - 50.0f * 50.0f, 0.2f);
  EXPECT_NEAR(areaOf(grown(frame, 25, Join::Miter, 4, 0.01f)), 150.0f * 150.0f,
              0.2f);
}

TEST(PhPathEditsTest, ALineDoesNotGrow) {
  const PhVectorPath made = grown(corner(), 10, Join::Miter, 4, 0.01f);
  EXPECT_EQ(made.points, corner().points);
}

// ── Restless ─────────────────────────────────────────────────────────────────

TEST(PhPathEditsTest, NoPointIsFurtherOffThanItMay) {
  Restless how;
  how.amount = 8.0f;
  how.spacing = 10.0f;
  how.smooth = false;
  float most = 0.0f;
  for (int step = 0; step < 50; ++step) {
    how.phase = step * 0.37;
    for (const PhVector2f &p : restless(circle(100.0f), how).points)
      most = std::max(most, std::abs(p.norm() - 100.0f));
  }
  EXPECT_LE(most, 8.05f);
  EXPECT_GT(most, 4.0f);
}

TEST(PhPathEditsTest, MovesWithoutAJumpAndTheSameWayAgain) {
  Restless how;
  how.amount = 10.0f;
  const PhVectorPath box = PhVectorPath::rect(0, 0, 200, 100);
  const PhVectorPath first = restless(box, how);
  EXPECT_EQ(first.points, restless(box, how).points);
  EXPECT_EQ(count(first, Step::Close), 1u);
  how.seed = 1;
  EXPECT_NE(first.points, restless(box, how).points);
  PhVectorPath before = restless(box, how);
  for (int step = 1; step < 300; ++step) {
    how.phase = step * 0.01;
    const PhVectorPath next = restless(box, how);
    ASSERT_EQ(next.points.size(), before.points.size());
    for (size_t i = 0; i < next.points.size(); ++i)
      EXPECT_LT(PhVector2f(next.points[i] - before.points[i]).norm(), 0.6f);
    before = next;
  }
}

TEST(PhPathEditsTest, ALittleOfItHardlyChangesTheShape) {
  Restless how;
  how.amount = 1e-4f;
  how.spacing = 30.0f;
  EXPECT_NEAR(areaOf(restless(circle(100.0f), how)), kPi * 1e4f, 40.0f);
  const PhVectorPath box = PhVectorPath::rect(0, 0, 200, 100);
  EXPECT_NEAR(areaOf(restless(box, how)), 2e4f, 1.0f);
  // Corners stay some however far apart its points are.
  how.spacing = 1e6f;
  EXPECT_NEAR(areaOf(restless(box, how)), 2e4f, 1.0f);
  // A line keeps its two ends.
  const PhVectorPath line = restless(corner(), how);
  expectNear(line.points.front(), {0.0f, 0.0f}, 1e-3f);
  expectNear(line.points.back(), {100.0f, 100.0f}, 1e-3f);
  how.amount = 0.0f;
  EXPECT_EQ(restless(box, how).points, box.points);
}

TEST(PhPathEditsTest, TooManyPointsAreFurtherApart) {
  Restless how;
  how.amount = 1.0f;
  how.spacing = 1e-3f;
  how.smooth = false;
  const PhVectorPath many = restless(PhVectorPath::rect(0, 0, 1e4f, 1e4f), how);
  EXPECT_GT(many.points.size(), 1000u);
  EXPECT_LT(many.points.size(), 5000u);
}

// ── Combined ─────────────────────────────────────────────────────────────────

TEST(PhPathEditsTest, TheInsidesOfSeveral) {
  // 100 each; the second shares 50 with either of the others, and all 25.
  const std::vector<PhVectorPath> three = {PhVectorPath::rect(0, 0, 10, 10),
                                           PhVectorPath::rect(5, 0, 10, 10),
                                           PhVectorPath::rect(5, 5, 10, 10)};
  const auto area = [&](Operation operation) {
    return areaOf(combined(three, operation, 0.01f));
  };
  EXPECT_NEAR(area(Operation::Union), 200.0f, 1e-2f);
  EXPECT_NEAR(area(Operation::Subtract), 50.0f, 1e-2f);
  EXPECT_NEAR(area(Operation::Intersect), 25.0f, 1e-2f);
  EXPECT_NEAR(area(Operation::Exclude), 150.0f, 1e-2f);
}

TEST(PhPathEditsTest, WhatIsInsideMakesAHole) {
  const std::vector<PhVectorPath> two = {circle(100.0f), circle(50.0f)};
  const PhVectorPath ring = combined(two, Operation::Subtract, 0.01f);
  EXPECT_EQ(count(ring, Step::Close), 2u);
  EXPECT_NEAR(areaOf(ring), kPi * 7500.0f, 15.0f);
  // Whichever way round either was drawn.
  std::vector<PhVectorPath> turned = {PhVectorPath::rect(0, 0, 10, 10),
                                      PhVectorPath::rect(2, 2, 5, 5)};
  std::ranges::reverse(turned[0].points);
  EXPECT_NEAR(areaOf(combined(turned, Operation::Subtract, 0.01f)), 75.0f,
              1e-2f);
  EXPECT_TRUE(combined({}, Operation::Union, 0.01f).steps.empty());
}

TEST(PhPathEditsTest, SomebodyGoesAlongAnOpenPathAndStraightOn) {
  PhVectorPath path;
  path.moveTo({50.0f, 50.0f}).moveTo({0.0f, 0.0f}); // of no length
  path.lineTo({10.0f, 0.0f})
      .cubicTo({15.0f, 0.0f}, {20.0f, 5.0f}, {20.0f, 10.0f});
  const Along along(path);
  EXPECT_FALSE(along.isClosed());
  EXPECT_NEAR(along.length(), lengthOf(path), 0.01f);
  const auto expectAt = [&](float far, const PhVector2f &at,
                            const PhVector2f &way) {
    const auto place = along.at(far);
    EXPECT_NEAR(PhVector2f(place.at - at).norm(), 0.0f, 1e-3f) << far;
    EXPECT_NEAR(PhVector2f(place.way - way).norm(), 0.0f, 1e-3f) << far;
  };
  expectAt(4.0f, {4.0f, 0.0f}, {1.0f, 0.0f});
  expectAt(-3.0f, {-3.0f, 0.0f}, {1.0f, 0.0f});
  expectAt(along.length(), {20.0f, 10.0f}, {0.0f, 1.0f});
  expectAt(along.length() + 5.0f, {20.0f, 15.0f}, {0.0f, 1.0f});
  // Half of a curve that is the same from both ends, and 1 long on the way.
  const float half = std::sqrt(0.5f);
  expectAt((10.0f + along.length()) * 0.5f, {16.875f, 3.125f}, {half, half});
  // As far on the way as it says, without a jump.
  auto before = along.at(0.0f);
  for (float far = 0.05f; far < along.length(); far += 0.05f) {
    const auto place = along.at(far);
    EXPECT_NEAR(PhVector2f(place.at - before.at).norm(), 0.05f, 1e-3f) << far;
    EXPECT_NEAR(place.way.norm(), 1.0f, 1e-4f);
    EXPECT_LT(PhVector2f(place.way - before.way).norm(), 0.02f) << far;
    before = place;
  }
}

TEST(PhPathEditsTest, SomebodyGoesAroundAClosedPathAgain) {
  const Along along(PhVectorPath::rect(0.0f, 0.0f, 10.0f, 5.0f));
  EXPECT_TRUE(along.isClosed());
  EXPECT_FLOAT_EQ(along.length(), 30.0f);
  for (const float far : {27.0f, -3.0f, 57.0f, -33.0f}) {
    EXPECT_NEAR(along.at(far).at.x(), 0.0f, 1e-4f) << far;
    EXPECT_NEAR(along.at(far).at.y(), 3.0f, 1e-4f) << far;
    EXPECT_NEAR(along.at(far).way.y(), -1.0f, 1e-4f) << far;
  }
  const float none = std::numeric_limits<float>::quiet_NaN();
  EXPECT_EQ(along.at(none).way, PhVector2f(1.0f, 0.0f));
  for (const PhVectorPath &nothing :
       {PhVectorPath(), PhVectorPath().moveTo({1.0f, 1.0f}).close(),
        PhVectorPath().moveTo({none, 1.0f}).lineTo({none, none})}) {
    EXPECT_EQ(Along(nothing).length(), 0.0f);
    EXPECT_EQ(Along(nothing).at(3.0f).at, PhVector2f(0.0f, 0.0f));
  }
}
