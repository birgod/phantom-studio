// A drawing as the triangles it becomes, without a GPU.

#include <render/PhDrawing.hpp>
#include <render/PhPanelPainter.hpp>

#include <cmath>
#include <limits>
#include <numbers>
#include <vector>

#include <gtest/gtest.h>

namespace {

constexpr float kNone = std::numeric_limits<float>::quiet_NaN();
constexpr float kPi = std::numbers::pi_v<float>;
const PhColor kRed(1.0f, 0.0f, 0.0f, 1.0f);
const PhColor kBlue(0.0f, 0.0f, 1.0f, 0.5f);

struct Made {
  PhDrawingShape shape;
  bool whole = true;

  explicit Made(PhDrawing &drawing, bool clip = true,
                PhVector2f frame = {100.0f, 50.0f},
                PhVector2f pixels = {100.0f, 50.0f})
      : _frame(frame) {
    shape.clear();
    shape.setFrame({frame, pixels, clip});
    for (const auto &part : drawing.parts())
      whole = shape.add(*part, PhPanelPainter::systemFace().get()) && whole;
  }
  size_t triangles() const { return shape.shape().indexCount() / 3; }
  // In the drawing's own size again, y down.
  PhVector2f corner(size_t index) const {
    const auto &s = shape.shape();
    const size_t at = s.indices[index] * 6u;
    return {s.vertices[at] * _frame.x(),
            (1.0f - s.vertices[at + 1]) * _frame.y()};
  }
  // Of the corner nearest to a place.
  PhColor colorAt(float x, float y) const {
    const auto &s = shape.shape();
    size_t best = 0;
    float nearest = std::numeric_limits<float>::max();
    for (size_t i = 0; i < triangles() * 3; ++i) {
      const PhVector2f p = corner(i);
      const float away = std::hypot(p.x() - x, p.y() - y);
      if (away < nearest) {
        nearest = away;
        best = s.indices[i] * 6u;
      }
    }
    return {s.vertices[best + 2], s.vertices[best + 3], s.vertices[best + 4],
            s.vertices[best + 5]};
  }
  float area() const {
    float sum = 0.0f;
    for (size_t i = 0; i < triangles() * 3; i += 3) {
      const PhVector2f a = corner(i), b = corner(i + 1), c = corner(i + 2);
      sum += std::abs((b.x() - a.x()) * (c.y() - a.y()) -
                      (c.x() - a.x()) * (b.y() - a.y())) *
             0.5f;
    }
    return sum;
  }
  // How many of the triangles a place is in.
  int over(float x, float y) const {
    int count = 0;
    for (size_t i = 0; i < triangles() * 3; i += 3) {
      const auto side = [&](const PhVector2f &a, const PhVector2f &b) {
        return (b.x() - a.x()) * (y - a.y()) - (x - a.x()) * (b.y() - a.y());
      };
      const PhVector2f a = corner(i), b = corner(i + 1), c = corner(i + 2);
      const float s0 = side(a, b), s1 = side(b, c), s2 = side(c, a);
      count += (s0 > 0 && s1 > 0 && s2 > 0) || (s0 < 0 && s1 < 0 && s2 < 0);
    }
    return count;
  }

private:
  PhVector2f _frame;
};

} // namespace

TEST(PhDrawing, ShapesAreAsLargeAsTheyAreSaidToBe) {
  PhDrawing rect;
  rect.rect({50, 25}, {40, 20}, kRed);
  EXPECT_NEAR(Made(rect).area(), 800.0f, 0.01f);

  PhDrawing turned;
  turned.rect({50, 25}, {40, 20}, kRed, 0.0f, 0.0f, 90.0f);
  const Made upright(turned);
  EXPECT_NEAR(upright.area(), 800.0f, 0.05f);
  EXPECT_EQ(upright.over(50.5f, 44.0f), 1);
  EXPECT_EQ(upright.over(69.0f, 25.2f), 0);

  PhDrawing disc;
  disc.ellipse({50, 25}, {40, 20}, kRed);
  EXPECT_NEAR(Made(disc).area(), kPi * 20.0f * 10.0f, 6.0f);

  PhDrawing ring;
  ring.ellipse({50, 25}, {40, 40}, kRed, 4.0f);
  const Made around(ring);
  EXPECT_NEAR(around.area(), kPi * 40.0f * 4.0f, 6.0f);
  EXPECT_EQ(around.over(50.3f, 25.2f), 0);

  PhDrawing frame;
  frame.rect({50, 25}, {40, 20}, kRed, 0.0f, 2.0f);
  EXPECT_NEAR(Made(frame).area(), 42.0f * 22.0f - 38.0f * 18.0f, 0.1f);
  PhDrawing soft;
  soft.rect({50, 25}, {40, 20}, kRed, 5.0f, 2.0f);
  EXPECT_NEAR(Made(soft).area(), 2.0f * (2 * 30 + 2 * 10 + kPi * 10), 1.0f);
}

// Clockwise from the right, as one sees it.
TEST(PhDrawing, ASliceIsBetweenItsAngles) {
  PhDrawing slice;
  slice.ellipse({50, 25}, {40, 40}, kRed, 0.0f, 0.0f, 0.0f, 270.0f);
  const Made made(slice);
  EXPECT_NEAR(made.area(), kPi * 400.0f * 0.75f, 5.0f);
  EXPECT_EQ(made.over(58.0f, 33.3f), 1) << "below on the right";
  EXPECT_EQ(made.over(42.0f, 17.1f), 1) << "above on the left";
  EXPECT_EQ(made.over(58.0f, 17.3f), 0) << "above on the right";
}

TEST(PhDrawing, AShapeMayGoInAndOutAndCrossItself) {
  PhDrawing arrow; // with a notch
  arrow.shape({{10, 10}, {50, 10}, {30, 20}, {50, 40}, {10, 40}}, kRed);
  const Made notched(arrow);
  EXPECT_EQ(notched.over(45.3f, 20.1f), 0);
  EXPECT_EQ(notched.over(15.3f, 25.1f), 1);
  EXPECT_NEAR(notched.area(), 1200.0f - 300.0f, 0.1f);

  PhDrawing star; // five lines from corner to corner, turning one way only
  std::vector<PhVector2f> points;
  for (int i = 0; i < 5; ++i) {
    const float angle = static_cast<float>(i) * 0.8f * kPi;
    points.push_back(
        {50.0f + std::cos(angle) * 20.0f, 25.0f + std::sin(angle) * 20.0f});
  }
  star.shape(points, kBlue);
  const Made crossed(star);
  EXPECT_EQ(crossed.over(50.2f, 25.1f), 1) << "the middle, and once only";
  EXPECT_EQ(crossed.over(66.0f, 25.1f), 1);
}

TEST(PhDrawing, WhatIsNoNumberIsLeftOut) {
  PhDrawing drawing;
  drawing.line({{10, 10}, {20, 10}, {kNone, 10}, {40, 10}, {60, 10}}, 1.0f,
               kRed);
  EXPECT_EQ(drawing.count(), 2u);
  EXPECT_NEAR(Made(drawing).area(), 30.0f, 0.01f);
  drawing.clear();
  drawing.rect({kNone, 1}, {10, 10}, kRed);
  drawing.ellipse({1, 1}, {kNone, 10}, kRed);
  drawing.shape({{0, 0}, {kNone, 0}, {1, 1}}, kRed);
  drawing.text("", {0, 0}, 10, kRed);
  drawing.rect({1, 1}, {10, 10}, PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  drawing.rect({1, 1}, {10, 0}, kRed);
  drawing.line({}, 1.0f, kRed);
  EXPECT_TRUE(drawing.empty());
}

// A line one can see through is as dark everywhere, at its corners too.
TEST(PhDrawing, AClosedLineHasNoEnds) {
  PhDrawing drawing;
  drawing.line({{20, 10}, {80, 10}, {80, 40}, {20, 40}}, 6.0f, kBlue, true);
  const Made made(drawing);
  EXPECT_NEAR(made.area(), 66.0f * 36.0f - 54.0f * 24.0f, 0.2f);
  EXPECT_EQ(made.over(17.5f, 7.7f), 1) << "the corner it begins at is sharp";
  EXPECT_EQ(made.over(20.3f, 11.1f), 1);
}

// A wave goes up and down at every pixel, and is as wide there as it is said
// to be; so is a line that comes back the way it went.
TEST(PhDrawing, ALineKeepsItsWidthWhereItTurnsBack) {
  std::vector<PhVector2f> wave;
  for (int i = 0; i < 20; ++i) {
    wave.push_back({static_cast<float>(i) * 2.0f, 10.0f});
    wave.push_back({static_cast<float>(i) * 2.0f, 110.0f});
  }
  PhDrawing drawing;
  drawing.line(wave, 1.0f, PhColor::White);
  // Up twenty times, and down again nineteen.
  EXPECT_NEAR(Made(drawing, false).area(), 3900.0f, 40.0f);
  PhDrawing back;
  back.line({{10.0f, 10.0f}, {60.0f, 10.0f}, {30.0f, 10.0f}}, 1.0f,
            PhColor::White);
  EXPECT_NEAR(Made(back).area(), 80.0f, 0.1f);
}

TEST(PhDrawing, ALineGoesFromOneWidthAndColourToTheNext) {
  PhDrawing::Pen pen;
  pen.widths = {2.0f, 10.0f, 0.0f};
  pen.colors = {kRed, PhColor(0.0f, 0.0f, 1.0f, 1.0f), PhColor::White};
  PhDrawing drawing;
  drawing.line({{20, 25}, {50, 25}, {80, 25}}, kBlue, pen);
  const Made made(drawing);
  // Two trapezoids, and a round end at the first point.
  EXPECT_NEAR(made.area(), 180.0f + 150.0f + kPi * 0.5f, 0.2f);
  EXPECT_EQ(made.over(49.0f, 29.1f), 1);
  EXPECT_EQ(made.over(22.0f, 29.1f), 0);
  EXPECT_NEAR(made.colorAt(20, 25).r, 1.0f, 1e-5f);
  EXPECT_NEAR(made.colorAt(50, 30).b, 1.0f, 1e-5f);
  EXPECT_NEAR(made.colorAt(50, 30).r, 0.0f, 1e-5f);

  // Cut at the edge of the drawing it has there what is between the two.
  PhDrawing out;
  pen.widths.clear();
  pen.width = 4.0f;
  pen.colors = {kRed, PhColor(0.0f, 0.0f, 1.0f, 1.0f)};
  out.line({{50, 25}, {150, 25}}, kBlue, pen);
  const PhColor edge = Made(out).colorAt(100, 25);
  EXPECT_NEAR(edge.r, 0.5f, 1e-4f);
  EXPECT_NEAR(edge.b, 0.5f, 1e-4f);

  // Where one is no number the line is broken.
  const std::vector<PhVector2f> five = {
      {10, 10}, {20, 10}, {30, 10}, {40, 10}, {50, 10}};
  PhDrawing broken;
  PhDrawing::Pen thin;
  thin.widths = {1.0f, 1.0f, kNone, 1.0f, 1.0f};
  broken.line(five, kRed, thin);
  EXPECT_NEAR(Made(broken).area(), 20.0f, 0.1f);
  thin.widths.clear();
  thin.width = 1.0f;
  thin.colors.assign(5, kRed);
  thin.colors[2].g = kNone;
  broken.clear();
  broken.line(five, kRed, thin);
  EXPECT_NEAR(Made(broken).area(), 20.0f, 0.1f);

  // Those that are not one for each point are passed over.
  PhDrawing other;
  other.line({{10, 10}, {20, 10}, {30, 10}}, kRed, pen);
  EXPECT_NEAR(Made(other).colorAt(30, 10).r, 1.0f, 1e-5f);
}

TEST(PhDrawing, ADashedLineIsInPieces) {
  PhDrawing::Pen pen;
  pen.width = 2.0f;
  pen.dash = 10.0f;
  pen.gap = 5.0f;
  const std::vector<PhVector2f> bent = {{10, 10}, {40, 10}, {40, 40}};
  PhDrawing drawing;
  drawing.line(bent, kRed, pen);
  EXPECT_EQ(drawing.count(), 4u) << "at 0, 15, 30 and 45 of 60";
  const Made made(drawing);
  EXPECT_NEAR(made.area(), 80.0f, 0.1f) << "its ends are flat";
  EXPECT_EQ(made.over(15.1f, 10.2f), 1);
  EXPECT_EQ(made.over(22.6f, 10.2f), 0);

  // A little on: what was drawn first is the rest of a piece.
  pen.dashOffset = 4.0f;
  drawing.clear();
  drawing.line(bent, kRed, pen);
  EXPECT_EQ(Made(drawing).over(15.1f, 10.2f), 1);
  EXPECT_EQ(Made(drawing).over(17.1f, 10.2f), 0);
  EXPECT_EQ(Made(drawing).over(22.6f, 10.2f), 1);
  // Backwards as well, and by whole rounds, which is nothing.
  pen.dashOffset = -15.0f * 7.0f;
  drawing.clear();
  drawing.line(bent, kRed, pen);
  EXPECT_NEAR(Made(drawing).area(), 80.0f, 0.1f);
  EXPECT_EQ(Made(drawing).over(15.1f, 10.2f), 1);

  // Too fine to be seen, or no numbers: one line.
  for (const float dash : {1e-6f, kNone}) {
    pen.dash = pen.gap = dash;
    drawing.clear();
    drawing.line(bent, kRed, pen);
    EXPECT_EQ(drawing.count(), 1u) << dash;
  }
}

TEST(PhDrawing, APartOfALineIsSeen) {
  PhDrawing::Pen pen;
  pen.width = 1.0f;
  const std::vector<PhVector2f> square = {{20, 5}, {60, 5}, {60, 45}, {20, 45}};
  const auto of = [&](float from, float to) {
    pen.from = from;
    pen.to = to;
    PhDrawing drawing;
    drawing.line(square, kRed, pen);
    return Made(drawing);
  };
  // Open, 120 long.
  EXPECT_NEAR(of(0.0f, 1.0f).area(), 120.0f, 0.1f);
  EXPECT_NEAR(of(0.25f, 0.5f).area(), 30.0f, 0.1f);
  EXPECT_EQ(of(0.0f, 0.5f).over(60.1f, 24.0f), 1);
  EXPECT_EQ(of(0.0f, 0.5f).over(60.1f, 26.0f), 0);
  EXPECT_EQ(of(0.5f, 0.5f).triangles(), 0u);
  EXPECT_EQ(of(0.6f, 0.4f).triangles(), 0u);
  EXPECT_NEAR(of(-1.0f, 2.0f).area(), 120.0f, 0.1f);
  EXPECT_NEAR(of(kNone, kNone).area(), 120.0f, 0.1f);

  // Closed, 160 long, and on past where it began.
  pen.closed = true;
  EXPECT_NEAR(of(0.0f, 1.0f).area(), 160.0f, 0.1f);
  const Made round = of(0.875f, 1.125f);
  EXPECT_NEAR(round.area(), 40.0f, 0.1f);
  EXPECT_EQ(round.over(20.1f, 15.2f), 1);
  EXPECT_EQ(round.over(30.2f, 5.1f), 1);
  EXPECT_EQ(round.over(20.1f, 35.2f), 0);
  EXPECT_NEAR(of(5.875f, 6.125f).area(), 40.0f, 0.1f) << "rounds before";
  EXPECT_NEAR(of(-0.125f, 0.125f).area(), 40.0f, 0.1f);

  // The dashes stay where they are while more of the line is seen.
  pen.closed = false;
  pen.dash = pen.gap = 10.0f;
  EXPECT_NEAR(of(0.0f, 1.0f).area(), 60.0f, 0.1f);
  EXPECT_NEAR(of(0.0f, 0.125f).area(), 10.0f, 0.1f);
  EXPECT_NEAR(of(0.125f, 0.5f).area(), 20.0f, 0.1f);
}

TEST(PhDrawing, ACurveGoesThroughThePoints) {
  // Points of a circle are one again.
  std::vector<PhVector2f> ring;
  for (int i = 0; i < 12; ++i) {
    const float angle = static_cast<float>(i) * kPi / 6.0f;
    ring.push_back(
        {50.0f + 20.0f * std::cos(angle), 25.0f + 20.0f * std::sin(angle)});
  }
  const auto round = PhDrawing::smoothed(ring, true);
  EXPECT_GT(round.size(), 40u);
  EXPECT_LT(round.size(), 200u);
  for (const PhVector2f &point : round)
    EXPECT_NEAR(std::hypot(point.x() - 50.0f, point.y() - 25.0f), 20.0f, 0.1f);
  EXPECT_NE(round.front(), round.back());

  PhDrawing::Pen pen;
  pen.width = 2.0f;
  pen.smooth = pen.closed = true;
  PhDrawing drawing;
  drawing.line(ring, kRed, pen);
  EXPECT_NEAR(Made(drawing).area(), 2.0f * kPi * 20.0f * 2.0f, 2.0f);

  // What is straight has no more points than it had.
  EXPECT_EQ(
      PhDrawing::smoothed({{0, 0}, {10, 0}, {20, 0}, {30, 0}}, false).size(),
      4u);
  EXPECT_EQ(PhDrawing::smoothed({{0, 0}, {10, 0}}, false).size(), 2u);
  // The same place twice is no trouble.
  for (const PhVector2f &point :
       PhDrawing::smoothed({{0, 0}, {0, 0}, {10, 10}, {10, 10}}, true))
    EXPECT_TRUE(std::isfinite(point.x()) && std::isfinite(point.y()));

  // Colours go along with it.
  pen.closed = false;
  pen.colors = {kRed, PhColor(0.0f, 1.0f, 0.0f, 1.0f), kRed};
  drawing.clear();
  drawing.line({{10, 40}, {50, 10}, {90, 40}}, kRed, pen);
  EXPECT_NEAR(Made(drawing).colorAt(50, 10).g, 1.0f, 1e-4f);
}

TEST(PhDrawing, IsAboutThePlaceItWasGiven) {
  PhDrawing drawing;
  drawing.place({50, 25}, 90.0f, 2.0f);
  drawing.rect({10, 0}, {4, 2}, kRed); // 20 below the place, turned
  drawing.line({{0, 0}, {5, 0}}, 1.0f, kRed);
  const Made made(drawing, false);
  EXPECT_NEAR(made.over(50.3f, 48.0f), 1, 0);
  EXPECT_EQ(made.over(50.3f, 50.0f), 0);
  EXPECT_NEAR(made.over(50.3f, 32.0f), 1, 0);
  drawing.clear();
  drawing.rect({10, 10}, {4, 4}, kRed);
  EXPECT_EQ(Made(drawing).over(10.3f, 10.1f), 1) << "cleared with the rest";
}

TEST(PhDrawing, NothingIsSeenOutsideOfItsFrame) {
  PhDrawing drawing;
  drawing.rect({0, 0}, {40, 40}, kRed);
  drawing.ellipse({500, 500}, {40, 40}, kRed);
  EXPECT_NEAR(Made(drawing).area(), 400.0f, 0.01f);
  EXPECT_NEAR(Made(drawing, false).area(), 1600.0f + kPi * 400.0f, 10.0f);
}

// Each corner has its mark's colour, and the later ones come later.
TEST(PhDrawing, KeepsColoursAndOrder) {
  PhDrawing under, over;
  under.rect({10, 10}, {4, 4}, kRed);
  ASSERT_EQ(under.parts().size(), 1u);
  over.add(under);
  over.rect({10, 10}, {4, 4}, kBlue);
  under.rect({10, 10}, {4, 4}, kBlue); // is not in `over`
  EXPECT_EQ(over.count(), 2u);
  EXPECT_EQ(over.parts().front(), under.parts().front()) << "shared";
  const Made made(over);
  const auto &shape = made.shape.shape();
  ASSERT_EQ(shape.indexCount(), 12u);
  EXPECT_EQ(shape.vertices[shape.indices[0] * 6 + 2], 1.0f);
  EXPECT_EQ(shape.vertices[shape.indices[11] * 6 + 4], 1.0f);
  EXPECT_EQ(shape.vertices[shape.indices[11] * 6 + 5], 0.5f);
  over.add(over);
  EXPECT_EQ(over.count(), 4u);
  over.dropParts(3);
  EXPECT_EQ(over.count(), 1u);
}

// Round however small the numbers are that say where it is.
TEST(PhDrawing, IsRoundAtTheSizeItIsSeen) {
  PhDrawing drawing;
  drawing.ellipse({0.5f, 0.5f}, {1.0f, 1.0f}, kRed);
  const Made made(drawing, true, {1.0f, 1.0f}, {500.0f, 500.0f});
  EXPECT_NEAR(made.area(), kPi * 0.25f, 0.001f);
}

TEST(PhDrawing, LettersStandWhereTheyAreAligned) {
  if (!PhPanelPainter::systemFace())
    GTEST_SKIP() << "no font on this machine";
  const auto span = [](PhTextAlign align) {
    PhDrawing drawing;
    drawing.text("HHH", {50, 25}, 10.0f, kRed, align);
    const Made made(drawing);
    PhVector2f least{1e9f, 1e9f}, most{-1e9f, -1e9f};
    for (size_t i = 0; i < made.triangles() * 3; ++i) {
      least = {std::min(least.x(), made.corner(i).x()),
               std::min(least.y(), made.corner(i).y())};
      most = {std::max(most.x(), made.corner(i).x()),
              std::max(most.y(), made.corner(i).y())};
    }
    return std::pair(least, most);
  };
  const auto [l0, l1] = span(PhTextAlign::Left);
  EXPECT_GE(l0.x(), 50.0f);
  EXPECT_LT(l0.x(), 53.0f);
  EXPECT_LT(l0.y(), 25.0f);
  EXPECT_GT(l1.y(), 25.0f);
  const auto [c0, c1] = span(PhTextAlign::Center);
  EXPECT_NEAR((c0.x() + c1.x()) * 0.5f, 50.0f, 1.0f);
  const auto [r0, r1] = span(PhTextAlign::Right);
  EXPECT_LE(r1.x(), 50.0f);
}

TEST(PhDrawing, StopsWhereItIsFull) {
  PhDrawing drawing;
  for (int i = 0; i < 300000; ++i)
    drawing.rect({10, 10}, {4, 4}, kRed);
  const Made made(drawing);
  EXPECT_FALSE(made.whole);
  EXPECT_EQ(made.triangles(), PhDrawingShape::MostTriangles);
}
