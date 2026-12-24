#include "PhLaserPlan.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <utility>

namespace {

constexpr float kPi = std::numbers::pi_v<float>;
// Places nearer than this are the same.
constexpr float kSame = 1e-4f;
// A line that turns less than this at a point is a curve there.
constexpr float kCorner = 25.0f * kPi / 180.0f;
// More lines than this are no picture any projector could show.
constexpr size_t kMostLines = 5000;

float distance(const PhVector2f &a, const PhVector2f &b) {
  return std::hypot(b.x() - a.x(), b.y() - a.y());
}
PhVector2f between(const PhVector2f &a, const PhVector2f &b, float at) {
  return {std::lerp(a.x(), b.x(), at), std::lerp(a.y(), b.y(), at)};
}
PhColor between(const PhColor &a, const PhColor &b, float at) {
  return {std::lerp(a.r, b.r, at), std::lerp(a.g, b.g, at),
          std::lerp(a.b, b.b, at), 1.0f};
}
bool isFinite(const PhVector2f &v) {
  return std::isfinite(v.x()) && std::isfinite(v.y());
}
PhLaserPoint point(const PhVector2f &at, const PhColor &light) {
  return {at.x(), at.y(), light.r, light.g, light.b};
}
PhLaserPoint dark(const PhVector2f &at) { return {at.x(), at.y()}; }

// A line with a light for each point, a closed one with its first again at the
// end.
struct Run {
  std::vector<PhVector2f> points;
  std::vector<PhColor> colors;
  bool closed = false;

  void add(const PhVector2f &at, const PhColor &light) {
    points.push_back(at);
    colors.push_back(light);
  }
};

// Which part of the way from `a` to `b` is within reach; none may be.
std::optional<std::pair<float, float>> within(const PhVector2f &a,
                                              const PhVector2f &b) {
  float from = 0.0f, to = 1.0f;
  const float d[2] = {b.x() - a.x(), b.y() - a.y()};
  const float p[2] = {a.x(), a.y()};
  for (int axis = 0; axis < 2; ++axis)
    for (const float side : {-1.0f, 1.0f}) {
      // Inside where side * place <= 1.
      const float way = side * d[axis], room = 1.0f - side * p[axis];
      if (way == 0.0f) {
        if (room < 0.0f)
          return std::nullopt;
      } else if (way > 0.0f) {
        to = std::min(to, room / way);
      } else {
        from = std::max(from, room / way);
      }
    }
  if (from > to)
    return std::nullopt;
  return std::pair(from, to);
}

// What of a line the projector reaches, in as many pieces as that is.
void addWithin(std::vector<Run> &out, const Run &line) {
  Run piece;
  const auto end = [&] {
    if (!piece.points.empty())
      out.push_back(std::exchange(piece, {}));
  };
  if (line.points.size() == 1) {
    const PhVector2f &at = line.points.front();
    if (std::abs(at.x()) <= 1.0f && std::abs(at.y()) <= 1.0f)
      out.push_back(line);
    return;
  }
  bool whole = true;
  for (size_t i = 0; i + 1 < line.points.size(); ++i) {
    const PhVector2f &a = line.points[i], &b = line.points[i + 1];
    const auto part = within(a, b);
    if (!part) {
      whole = false;
      end();
      continue;
    }
    const auto at = [&](float t) {
      const PhVector2f p = between(a, b, t);
      return PhVector2f{std::clamp(p.x(), -1.0f, 1.0f),
                        std::clamp(p.y(), -1.0f, 1.0f)};
    };
    if (part->first > 0.0f) {
      whole = false;
      end();
    }
    if (piece.points.empty())
      piece.add(at(part->first),
                between(line.colors[i], line.colors[i + 1], part->first));
    piece.add(at(part->second),
              between(line.colors[i], line.colors[i + 1], part->second));
    if (part->second < 1.0f) {
      whole = false;
      end();
    }
  }
  piece.closed = whole && line.closed;
  end();
}

// How far around it goes at `b`, 0 to pi.
float turnAt(const PhVector2f &a, const PhVector2f &b, const PhVector2f &c) {
  const float x1 = b.x() - a.x(), y1 = b.y() - a.y();
  const float x2 = c.x() - b.x(), y2 = c.y() - b.y();
  return std::abs(std::atan2(x1 * y2 - y1 * x2, x1 * x2 + y1 * y2));
}

class Planner {
public:
  Planner(const PhLaserPace &pace, PhLaserPlan &plan)
      : _step(std::max(pace.lineStep, 1e-4f) * 2.0f), _pace(pace),
        _out(plan.points) {}

  // From one corner to the next in steps of the same length, whatever points
  // the line was given with, and a while longer at each corner.
  void draw(const Run &run) {
    const PhVector2f &start = run.points.front();
    const bool goesOn = !_out.empty() &&
                        distance({_out.back().x, _out.back().y}, start) < kSame;
    if (!_out.empty() && !goesOn) {
      dwell(dark({_out.back().x, _out.back().y}), (_pace.endPoints + 1) / 2);
      phLaserJump(_out, {_out.back().x, _out.back().y}, start, _pace.jumpStep);
    }
    if (!goesOn)
      dwell(dark(start), _pace.endPoints);
    // Where another line ended, it may go on another way.
    dwell(point(start, run.colors.front()),
          1 + (goesOn ? _pace.cornerPoints / 2 : 0));
    if (run.points.size() == 1) {
      dwell(point(start, run.colors.front()), _pace.cornerPoints + 1);
      return;
    }
    size_t from = 0;
    for (size_t i = 1; i < run.points.size(); ++i) {
      const bool last = i + 1 == run.points.size();
      const float turn =
          last ? 0.0f
               : turnAt(run.points[i - 1], run.points[i], run.points[i + 1]);
      if (!last && turn < kCorner)
        continue;
      stretch(run, from, i);
      dwell(point(run.points[i], run.colors[i]),
            static_cast<int>(std::lround(
                static_cast<float>(_pace.cornerPoints) * turn / kPi)));
      from = i;
    }
  }
  void end() {
    if (!_out.empty())
      dwell(dark({_out.back().x, _out.back().y}), (_pace.endPoints + 1) / 2);
  }

private:
  void dwell(const PhLaserPoint &at, int count) {
    if (count > 0)
      _out.insert(_out.end(), static_cast<size_t>(count), at);
  }
  // Without its first point, which is there.
  void stretch(const Run &run, size_t from, size_t to) {
    float length = 0.0f;
    for (size_t i = from; i < to; ++i)
      length += distance(run.points[i], run.points[i + 1]);
    const auto steps =
        std::max(1, static_cast<int>(std::ceil(length / _step - 1e-3f)));
    size_t i = from;
    float passed = 0.0f;
    float piece = distance(run.points[i], run.points[i + 1]);
    for (int step = 1; step < steps; ++step) {
      const float want =
          length * static_cast<float>(step) / static_cast<float>(steps);
      while (i + 2 <= to && passed + piece < want) {
        passed += piece;
        ++i;
        piece = distance(run.points[i], run.points[i + 1]);
      }
      const float at =
          piece > 0.0f ? std::clamp((want - passed) / piece, 0.0f, 1.0f) : 0.0f;
      _out.push_back(point(between(run.points[i], run.points[i + 1], at),
                           between(run.colors[i], run.colors[i + 1], at)));
    }
    _out.push_back(point(run.points[to], run.colors[to]));
  }

  const float _step;
  const PhLaserPace &_pace;
  std::vector<PhLaserPoint> &_out;
};

// To begin somewhere else on it.
void beginAt(Run &run, size_t first) {
  if (!run.closed || first == 0)
    return;
  run.points.pop_back();
  run.colors.pop_back();
  const auto by = static_cast<std::ptrdiff_t>(first % run.points.size());
  std::ranges::rotate(run.points, run.points.begin() + by);
  std::ranges::rotate(run.colors, run.colors.begin() + by);
  run.points.push_back(run.points.front());
  run.colors.push_back(run.colors.front());
}

} // namespace

PhVector2f PhLaserPlacement::operator()(const PhVector2f &place) const {
  const float x = place.x() * size.x() * (mirrorX ? -1.0f : 1.0f);
  const float y = place.y() * size.y() * (mirrorY ? -1.0f : 1.0f);
  const float c = std::cos(turn * kPi / 180.0f),
              s = std::sin(turn * kPi / 180.0f);
  return {position.x() + x * c + y * s, position.y() - x * s + y * c};
}

void phLaserJump(std::vector<PhLaserPoint> &out, const PhVector2f &from,
                 const PhVector2f &to, float jumpStep) {
  const float length = distance(from, to);
  if (length < kSame)
    return;
  // In its middle it is half as fast again as it would be all along.
  const int steps =
      std::max(2, static_cast<int>(std::ceil(
                      1.5f * length / (std::max(jumpStep, 1e-3f) * 2.0f))));
  for (int i = 1; i <= steps; ++i) {
    const float t = static_cast<float>(i) / static_cast<float>(steps);
    out.push_back(dark(between(from, to, t * t * (3.0f - 2.0f * t))));
  }
  out.back() = dark(to);
}

PhLaserPlan phLaserPlan(const PhLaserLines &lines,
                        const PhLaserPlacement &placement,
                        const PhLaserPace &pace, size_t mostPoints) {
  PhLaserPlan plan;
  std::vector<Run> runs;
  for (size_t n = 0; n < lines.size(); ++n) {
    const PhLaserLine &line = lines[n];
    if (runs.size() >= kMostLines) {
      plan.leftOut = lines.size() - n;
      break;
    }
    if (line.points.empty() ||
        (line.colors.size() != 1 && line.colors.size() != line.points.size()))
      continue;
    Run run;
    run.closed = line.closed && line.points.size() > 2;
    for (size_t i = 0; i < line.points.size(); ++i) {
      const PhVector2f at = placement(line.points[i]);
      // The same place twice has no direction.
      if (isFinite(at) &&
          (run.points.empty() || distance(run.points.back(), at) > 1e-6f))
        run.add(at, line.colorAt(i));
    }
    if (run.points.empty())
      continue;
    run.closed = run.closed && run.points.size() > 2;
    if (run.closed)
      run.add(PhVector2f(run.points.front()), PhColor(run.colors.front()));
    addWithin(runs, run);
  }

  // Of a closed line some of its places are looked at to choose the line, and
  // all of them once it is: the fewer the more lines there are, as each is
  // looked at for every other.
  const size_t looks =
      std::clamp<size_t>(4000 / std::max<size_t>(runs.size(), 1), 1, 16);
  Planner planner(pace, plan);
  PhVector2f at{0.0f, 0.0f};
  while (!runs.empty()) {
    size_t best = 0;
    bool backwards = false;
    float nearest = std::numeric_limits<float>::max();
    for (size_t i = 0; i < runs.size(); ++i) {
      const Run &run = runs[i];
      const auto look = [&](const PhVector2f &place, bool fromEnd) {
        const float x = place.x() - at.x(), y = place.y() - at.y();
        if (const float d = x * x + y * y; d < nearest) {
          nearest = d;
          best = i;
          backwards = fromEnd;
        }
      };
      if (run.closed) {
        const size_t every = std::max<size_t>(1, run.points.size() / looks);
        for (size_t k = 0; k < run.points.size(); k += every)
          look(run.points[k], false);
      } else {
        look(run.points.front(), false);
        look(run.points.back(), true);
      }
    }
    Run run = std::move(runs[best]);
    runs[best] = std::move(runs.back());
    runs.pop_back();
    if (run.closed) {
      const auto first = std::ranges::min_element(
          run.points, {}, [&](const PhVector2f &p) { return distance(at, p); });
      beginAt(run, static_cast<size_t>(first - run.points.begin()));
    } else if (backwards) {
      std::ranges::reverse(run.points);
      std::ranges::reverse(run.colors);
    }
    const size_t had = plan.points.size();
    planner.draw(run);
    if (plan.points.size() > mostPoints) {
      plan.points.resize(had);
      ++plan.leftOut;
      continue; // a shorter one may still fit
    }
    ++plan.lines;
    at = run.points.back();
  }
  planner.end();
  return plan;
}
