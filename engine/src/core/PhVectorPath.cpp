#include "core/PhVectorPath.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace {

// Points of one path: past them its curves are lines.
constexpr size_t kMostPoints = size_t{1} << 21;

PhVector2f onCurve(const std::array<PhVector2f, 4> &p, float t) {
  const float u = 1.0f - t;
  return PhVector2f(p[0] * (u * u * u) + p[1] * (3.0f * u * u * t) +
                    p[2] * (3.0f * u * t * t) + p[3] * (t * t * t));
}

} // namespace

// ── Transforms ───────────────────────────────────────────────────────────────

PhVector2f PhVectorTransforms::moved(const PhVectorTransform &m,
                                     const PhVector2f &p) {
  return {m[0] * p.x() + m[2] * p.y() + m[4],
          m[1] * p.x() + m[3] * p.y() + m[5]};
}

PhVectorTransform PhVectorTransforms::joined(const PhVectorTransform &a,
                                             const PhVectorTransform &b) {
  return {b[0] * a[0] + b[2] * a[1],        b[1] * a[0] + b[3] * a[1],
          b[0] * a[2] + b[2] * a[3],        b[1] * a[2] + b[3] * a[3],
          b[0] * a[4] + b[2] * a[5] + b[4], b[1] * a[4] + b[3] * a[5] + b[5]};
}

std::optional<PhVectorTransform>
PhVectorTransforms::inverted(const PhVectorTransform &m) {
  const double turn = double(m[0]) * m[3] - double(m[1]) * m[2];
  if (!std::isfinite(turn) || std::abs(turn) < 1e-20)
    return std::nullopt;
  const auto of = [&](double value) {
    return static_cast<float>(value / turn);
  };
  return PhVectorTransform{of(m[3]),
                           of(-m[1]),
                           of(-m[2]),
                           of(m[0]),
                           of(double(m[2]) * m[5] - double(m[3]) * m[4]),
                           of(double(m[1]) * m[4] - double(m[0]) * m[5])};
}

float PhVectorTransforms::scaleOf(const PhVectorTransform &m) {
  return std::sqrt(std::abs(m[0] * m[3] - m[1] * m[2]));
}

bool PhVectorTransforms::keepsCircles(const PhVectorTransform &m) {
  const PhVector2f x(m[0], m[1]), y(m[2], m[3]);
  const float size = std::max(x.norm(), y.norm());
  return std::abs(x.norm() - y.norm()) < 1e-3f * size &&
         std::abs(x.dot(y)) < 1e-3f * size * size;
}

PhVectorTransforms::Ellipse
PhVectorTransforms::ellipseOf(const PhVectorTransform &m) {
  if (keepsCircles(m))
    return {{1.0f, 0.0f}, {scaleOf(m), scaleOf(m)}};
  // Its axes are those of the matrix times itself turned over.
  const double xx = double(m[0]) * m[0] + double(m[2]) * m[2];
  const double xy = double(m[0]) * m[1] + double(m[2]) * m[3];
  const double yy = double(m[1]) * m[1] + double(m[3]) * m[3];
  const double turn = 0.5 * std::atan2(2.0 * xy, xx - yy);
  const double most =
      std::sqrt(0.5 * (xx + yy) + std::hypot(0.5 * (xx - yy), xy));
  const double area = std::abs(double(m[0]) * m[3] - double(m[1]) * m[2]);
  return {
      {static_cast<float>(std::cos(turn)), static_cast<float>(std::sin(turn))},
      {static_cast<float>(most),
       static_cast<float>(most > 0.0 ? area / most : 0.0)}};
}

PhVectorTransform PhVectorTransforms::placing(const PhVector2f &anchor,
                                              const PhVector2f &to,
                                              float degrees,
                                              const PhVector2f &scale) {
  const float turn = degrees * std::numbers::pi_v<float> / 180.0f;
  const float c = std::cos(turn), s = std::sin(turn);
  const float a = c * scale.x(), b = s * scale.x(), d = -s * scale.y(),
              e = c * scale.y();
  return {a,
          b,
          d,
          e,
          to.x() - a * anchor.x() - d * anchor.y(),
          to.y() - b * anchor.x() - e * anchor.y()};
}

// ── Path ─────────────────────────────────────────────────────────────────────

PhVectorPath &PhVectorPath::moveTo(const PhVector2f &to) {
  steps.push_back(Step::Move);
  points.push_back(to);
  return *this;
}

PhVectorPath &PhVectorPath::lineTo(const PhVector2f &to) {
  steps.push_back(Step::Line);
  points.push_back(to);
  return *this;
}

PhVectorPath &PhVectorPath::cubicTo(const PhVector2f &a, const PhVector2f &b,
                                    const PhVector2f &to) {
  steps.push_back(Step::Cubic);
  points.insert(points.end(), {a, b, to});
  return *this;
}

PhVectorPath &PhVectorPath::close() {
  steps.push_back(Step::Close);
  return *this;
}

PhVectorPath PhVectorPath::rect(float x, float y, float width, float height) {
  PhVectorPath path;
  path.moveTo({x, y})
      .lineTo({x + width, y})
      .lineTo({x + width, y + height})
      .lineTo({x, y + height})
      .close();
  return path;
}

PhVectorPath PhVectorPath::ellipse(const PhVector2f &middle,
                                   const PhVector2f &radii) {
  constexpr float k = 0.5522847498f; // a quarter of a circle as a cubic
  const float x = radii.x(), y = radii.y();
  const auto at = [&](float u, float v) {
    return PhVector2f(middle.x() + u * x, middle.y() + v * y);
  };
  PhVectorPath path;
  path.moveTo(at(1, 0))
      .cubicTo(at(1, k), at(k, 1), at(0, 1))
      .cubicTo(at(-k, 1), at(-1, k), at(-1, 0))
      .cubicTo(at(-1, -k), at(-k, -1), at(0, -1))
      .cubicTo(at(k, -1), at(1, -k), at(1, 0))
      .close();
  return path;
}

std::optional<PhVectorPath::Bounds>
PhVectorPath::bounds(const PhVectorTransform &m) const {
  std::optional<Bounds> result;
  const auto add = [&](const PhVector2f &p) {
    if (!std::isfinite(p.x()) || !std::isfinite(p.y()))
      return;
    if (!result)
      result = Bounds{p, p};
    result->least = {std::min(result->least.x(), p.x()),
                     std::min(result->least.y(), p.y())};
    result->most = {std::max(result->most.x(), p.x()),
                    std::max(result->most.y(), p.y())};
  };
  size_t next = 0;
  std::array<PhVector2f, 4> p;
  p[0] = {0.0f, 0.0f};
  PhVector2f start = p[0];
  for (const Step step : steps) {
    const size_t takes = step == Step::Cubic ? 3 : step == Step::Close ? 0 : 1;
    if (next + takes > points.size())
      break;
    for (size_t i = 0; i < takes; ++i)
      p[i + 1] = PhVectorTransforms::moved(m, points[next + i]);
    next += takes;
    if (step == Step::Close) {
      p[0] = start;
      continue;
    }
    if (step == Step::Move)
      start = p[1];
    add(p[takes]);
    if (step == Step::Cubic)
      for (int axis = 0; axis < 2; ++axis) {
        // Where it turns back, between its ends.
        const double a = double(p[3][axis]) - 3.0 * p[2][axis] +
                         3.0 * p[1][axis] - p[0][axis];
        const double b =
            2.0 * (double(p[2][axis]) - 2.0 * p[1][axis] + p[0][axis]);
        const double c = double(p[1][axis]) - p[0][axis];
        const auto turns = [&](double t) {
          if (t > 0.0 && t < 1.0)
            add(onCurve(p, static_cast<float>(t)));
        };
        if (std::abs(a) < 1e-9) {
          if (std::abs(b) > 1e-12)
            turns(-c / b);
        } else if (const double root = b * b - 4.0 * a * c; root >= 0.0) {
          turns((-b + std::sqrt(root)) / (2.0 * a));
          turns((-b - std::sqrt(root)) / (2.0 * a));
        }
      }
    p[0] = p[takes];
  }
  return result;
}

std::vector<PhVectorPath::Line> PhVectorPath::lines(const PhVectorTransform &m,
                                                    float tolerance) const {
  std::vector<Line> result;
  Line line;
  std::array<PhVector2f, 4> p;
  PhVector2f start{0.0f, 0.0f};
  size_t next = 0, made = 0;
  const auto end = [&](bool closed) {
    line.closed = closed;
    while (closed && line.points.size() > 1 &&
           line.points.front() == line.points.back())
      line.points.pop_back();
    if (!line.points.empty())
      result.push_back(std::move(line));
    line = {};
  };
  for (const Step step : steps) {
    const size_t takes = step == Step::Cubic ? 3 : step == Step::Close ? 0 : 1;
    if (next + takes > points.size())
      break;
    for (size_t i = 0; i < takes; ++i)
      p[i + 1] = PhVectorTransforms::moved(m, points[next + i]);
    next += takes;
    if (step == Step::Close) {
      end(true);
      continue;
    }
    if (step == Step::Move) {
      end(false);
      start = p[1];
      line.points.push_back(start);
      continue;
    }
    // One that goes on after it was closed does so from where it began.
    if (line.points.empty())
      line.points.push_back(start);
    if (step == Step::Line) {
      line.points.push_back(p[1]);
      continue;
    }
    p[0] = line.points.back();
    // How far it can be from the line at most, by how much it bends.
    const float bend = std::max(PhVector2f(p[0] - p[1] * 2.0f + p[2]).norm(),
                                PhVector2f(p[1] - p[2] * 2.0f + p[3]).norm());
    const float wanted = std::ceil(std::sqrt(0.75f * bend / tolerance));
    const int count = std::isfinite(wanted) && made < kMostPoints
                          ? static_cast<int>(std::clamp(wanted, 1.0f, 256.0f))
                          : 1;
    made += static_cast<size_t>(count);
    for (int i = 1; i < count; ++i)
      line.points.push_back(
          onCurve(p, static_cast<float>(i) / static_cast<float>(count)));
    line.points.push_back(p[3]);
  }
  end(false);
  return result;
}
