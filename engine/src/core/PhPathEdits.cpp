#include "core/PhPathEdits.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <numbers>
#include <utility>
#include <vector>

namespace {

using Step = PhVectorPath::Step;
using PhOutlines::Outline;

constexpr float kPi = std::numbers::pi_v<float>;
// Where a way turns by more than this at once, it has a corner.
constexpr float kCorner = 0.17f;
// Points of a restless outline: past them they are further apart.
constexpr int kMostPoints = 4096;

bool isFinite(const PhVector2f &p) {
  return std::isfinite(p.x()) && std::isfinite(p.y());
}
PhVector2f between(const PhVector2f &a, const PhVector2f &b, float t) {
  return PhVector2f(a + (b - a) * t);
}

// A line or a curve, and how far along it its places are.
struct Side {
  static constexpr int kCuts = 32;

  std::array<PhVector2f, 4> p; // of a line, only the first and the last
  bool curve = false;
  float length = 0.0f;
  std::array<float, kCuts + 1> upTo{}; // of a curve

  PhVector2f at(float t) const {
    if (!curve)
      return between(p[0], p[3], t);
    const float u = 1.0f - t;
    return PhVector2f(p[0] * (u * u * u) + p[1] * (3.0f * u * u * t) +
                      p[2] * (3.0f * u * t * t) + p[3] * (t * t * t));
  }
  void measure() {
    if (!curve) {
      length = PhVector2f(p[3] - p[0]).norm();
      return;
    }
    PhVector2f before = p[0];
    for (int i = 1; i <= kCuts; ++i) {
      const PhVector2f next = at(static_cast<float>(i) / kCuts);
      upTo[static_cast<size_t>(i)] =
          upTo[static_cast<size_t>(i - 1)] + PhVector2f(next - before).norm();
      before = next;
    }
    length = upTo.back();
  }
  // Where on it so much of its length is behind.
  float after(float far) const {
    if (!(far > 0.0f))
      return 0.0f;
    if (far >= length)
      return 1.0f;
    if (!curve)
      return far / length;
    const auto next = std::ranges::upper_bound(upTo, far);
    const auto i = std::clamp<std::ptrdiff_t>(next - upTo.begin(), 1, kCuts);
    const float low = upTo[static_cast<size_t>(i - 1)],
                high = upTo[static_cast<size_t>(i)];
    const float part = high > low ? (far - low) / (high - low) : 0.0f;
    return (static_cast<float>(i - 1) + part) / kCuts;
  }
  // The way it goes there, 1 long.
  PhVector2f way(float t) const {
    if (t <= 0.0f || !curve)
      return leaves();
    if (t >= 1.0f)
      return arrives();
    const float u = 1.0f - t;
    const PhVector2f by((p[1] - p[0]) * (u * u) +
                        (p[2] - p[1]) * (2.0f * u * t) +
                        (p[3] - p[2]) * (t * t));
    const float speed = by.norm();
    // Where it turns back in one point.
    return speed > length * 1e-4f ? PhVector2f(by * (1.0f / speed)) : leaves();
  }
  Side part(float from, float to) const {
    Side made;
    made.curve = curve;
    if (!curve) {
      made.p = {at(from), PhVector2f(0.0f, 0.0f), PhVector2f(0.0f, 0.0f),
                at(to)};
    } else {
      // Off its end first, then its beginning.
      std::array<PhVector2f, 4> q = p;
      if (to < 1.0f) {
        const PhVector2f a = between(q[0], q[1], to),
                         b = between(q[1], q[2], to),
                         c = between(q[2], q[3], to), d = between(a, b, to),
                         e = between(b, c, to);
        q = {q[0], a, d, between(d, e, to)};
      }
      if (from > 0.0f && to > 0.0f) {
        const float t = from / to;
        const PhVector2f a = between(q[0], q[1], t), b = between(q[1], q[2], t),
                         c = between(q[2], q[3], t), d = between(a, b, t),
                         e = between(b, c, t);
        q = {between(d, e, t), e, c, q[3]};
      }
      made.p = q;
    }
    made.measure();
    return made;
  }
  // The way it goes at its beginning and at its end, 1 long; 0 for a dot.
  PhVector2f leaves() const {
    if (!curve)
      return towards(p[0], {p[3]});
    return towards(p[0], {p[1], p[2], p[3]});
  }
  PhVector2f arrives() const {
    if (!curve)
      return towards(p[0], {p[3]});
    return PhVector2f(towards(p[3], {p[2], p[1], p[0]}) * -1.0f);
  }

private:
  // To the first of them that is somewhere else.
  PhVector2f towards(const PhVector2f &from,
                     std::initializer_list<PhVector2f> to) const {
    for (const PhVector2f &each : to) {
      const PhVector2f way(each - from);
      if (const float far = way.norm(); far > length * 1e-4f && far > 0.0f)
        return PhVector2f(way * (1.0f / far));
    }
    return {0.0f, 0.0f};
  }
};

// One outline.
struct Way {
  std::vector<Side> sides;
  bool closed = false;

  float length() const {
    float sum = 0.0f;
    for (const Side &side : sides)
      sum += side.length;
    return sum;
  }
};

std::vector<Way> waysOf(const PhVectorPath &path) {
  std::vector<Way> ways;
  Way way;
  PhVector2f start{0.0f, 0.0f}, at = start;
  const auto add = [&](Side side) {
    for (const PhVector2f &p : side.p)
      if (!isFinite(p))
        return;
    side.measure();
    if (side.length > 0.0f && std::isfinite(side.length))
      way.sides.push_back(std::move(side));
  };
  const auto line = [&](const PhVector2f &to) {
    Side side;
    side.p = {at, at, to, to};
    add(side);
  };
  const auto end = [&](bool closed) {
    way.closed = closed;
    if (!way.sides.empty())
      ways.push_back(std::move(way));
    way = {};
  };
  size_t next = 0;
  for (const Step step : path.steps) {
    const size_t takes = step == Step::Cubic ? 3 : step == Step::Close ? 0 : 1;
    if (next + takes > path.points.size())
      break;
    const PhVector2f *p = path.points.data() + next;
    next += takes;
    if (step == Step::Move) {
      end(false);
      start = p[0];
    } else if (step == Step::Line) {
      line(p[0]);
    } else if (step == Step::Cubic) {
      Side side;
      side.p = {at, p[0], p[1], p[2]};
      side.curve = true;
      add(side);
    } else {
      line(start);
      end(true);
      at = start;
      continue;
    }
    at = p[takes - 1];
  }
  end(false);
  return ways;
}

void addSides(PhVectorPath &path, const std::vector<Side> &sides) {
  for (const Side &side : sides)
    if (side.curve)
      path.cubicTo(side.p[1], side.p[2], side.p[3]);
    else
      path.lineTo(side.p[3]);
}
void addWay(PhVectorPath &path, const Way &way) {
  if (way.sides.empty())
    return;
  path.moveTo(way.sides.front().p[0]);
  addSides(path, way.sides);
  if (way.closed)
    path.close();
}

// What is from one length along them to another.
std::vector<Side> partOf(const std::vector<Side> &sides, float from, float to) {
  std::vector<Side> made;
  float behind = 0.0f;
  for (const Side &side : sides) {
    const float a = from - behind, b = to - behind;
    behind += side.length;
    if (a >= side.length || b <= 0.0f)
      continue;
    if (a <= 0.0f && b >= side.length) {
      made.push_back(side);
      continue;
    }
    if (Side part = side.part(side.after(a), side.after(b)); part.length > 0.0f)
      made.push_back(std::move(part));
  }
  return made;
}

// Its sides from corner to corner. A closed one without a corner is one run
// that has none at its ends, and one that is not closed has none at its two.
struct Run {
  std::vector<Side> sides;
  float length = 0.0f;
};
std::vector<Run> runsOf(const Way &way, bool &cornered) {
  const size_t count = way.sides.size();
  const auto turnsBefore = [&](size_t i) {
    const PhVector2f in = way.sides[(i + count - 1) % count].arrives(),
                     out = way.sides[i].leaves();
    return std::abs(std::atan2(in.x() * out.y() - in.y() * out.x(),
                               in.dot(out))) > kCorner;
  };
  size_t first = 0;
  cornered = false;
  if (way.closed) {
    while (first < count && !turnsBefore(first))
      ++first;
    cornered = first < count;
    first %= count;
  }
  std::vector<Run> runs;
  for (size_t i = 0; i < count; ++i) {
    const size_t k = (first + i) % count;
    if (i == 0 || turnsBefore(k))
      runs.emplace_back();
    runs.back().sides.push_back(way.sides[k]);
    runs.back().length += way.sides[k].length;
  }
  return runs;
}

std::vector<Outline> ringsOf(const PhVectorPath &path, float tolerance) {
  std::vector<Outline> rings;
  for (auto &line : path.lines(PhVectorTransforms::kIdentity, tolerance))
    if (line.closed)
      rings.push_back(std::move(line.points));
  return rings;
}
void addRings(PhVectorPath &path, const std::vector<Outline> &rings) {
  for (const Outline &ring : rings) {
    if (ring.size() < 3)
      continue;
    path.moveTo(ring.front());
    for (size_t i = 1; i < ring.size(); ++i)
      path.lineTo(ring[i]);
    path.close();
  }
}

uint64_t mixed(uint64_t value) {
  value += 0x9e3779b97f4a7c15ull;
  value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ull;
  value = (value ^ (value >> 27)) * 0x94d049bb133111ebull;
  return value ^ (value >> 31);
}
// 0 to 1.
float share(uint64_t value) {
  return static_cast<float>(value >> 40) / static_cast<float>(1 << 24);
}

// Where one of many points is at `phase`, 1 off at most: from one place to the
// next without a stop, and no two of them there at once.
PhVector2f wander(uint64_t point, double phase) {
  phase += share(mixed(point));
  const double whole = std::floor(phase);
  const float t = static_cast<float>(phase - whole);
  const auto place = [&](int64_t step) {
    const uint64_t a = mixed(point ^ mixed(static_cast<uint64_t>(step)));
    const float turn = share(a) * 2.0f * kPi;
    const float far = std::sqrt(share(mixed(a)));
    return PhVector2f(std::cos(turn) * far, std::sin(turn) * far);
  };
  const int64_t at = std::abs(whole) < 9e15 ? static_cast<int64_t>(whole) : 0;
  const PhVector2f a = place(at - 1), b = place(at), c = place(at + 1),
                   d = place(at + 2);
  PhVector2f made(b * 2.0f + (c - a) * t +
                  (a * 2.0f - b * 5.0f + c * 4.0f - d) * (t * t) +
                  (b * 3.0f - a - c * 3.0f + d) * (t * t * t));
  made = PhVector2f(made * 0.5f);
  const float far = made.norm();
  return far > 1.0f ? PhVector2f(made * (1.0f / far)) : made;
}

} // namespace

PhVectorPath PhPathEdits::trimmed(const PhVectorPath &path, float from,
                                  float to, bool each) {
  if (!std::isfinite(from) || !std::isfinite(to) || !(to > from))
    return {};
  // Both may have been moved on, and lost a little by it.
  if (to - from >= 1.0f - 1e-5f)
    return path;
  const float span = to - from;
  from -= std::floor(from);
  const std::vector<Way> ways = waysOf(path);
  float all = 0.0f;
  for (const Way &way : ways)
    all += way.length();

  PhVectorPath made;
  float behind = 0.0f;
  for (const Way &way : ways) {
    const float length = way.length();
    const float whole = each ? length : all;
    const float start = from * whole - (each ? 0.0f : behind);
    const float end = start + span * whole;
    behind += length;
    // What is past the end of all goes on at the beginning.
    const auto within = [&](float a, float b) {
      a = std::max(a, 0.0f);
      b = std::min(b, length);
      return b > a ? partOf(way.sides, a, b) : std::vector<Side>();
    };
    if ((start <= 0.0f && end >= length) ||
        (start <= whole && end - whole >= length)) {
      addWay(made, way);
      continue;
    }
    std::vector<Side> first = within(start, end),
                      again = within(start - whole, end - whole);
    if (first.empty())
      first = std::exchange(again, {});
    if (first.empty())
      continue;
    made.moveTo(first.front().p[0]);
    addSides(made, first);
    if (again.empty())
      continue;
    // One piece across where a closed one begins.
    if (!(way.closed && end >= length && start - whole <= 0.0f))
      made.moveTo(again.front().p[0]);
    addSides(made, again);
  }
  return made;
}

PhVectorPath PhPathEdits::rounded(const PhVectorPath &path, float radius,
                                  bool alongSides) {
  if (!(radius > 0.0f) || !std::isfinite(radius))
    return path;
  PhVectorPath made;
  for (const Way &way : waysOf(path)) {
    bool cornered = false;
    std::vector<Run> runs = runsOf(way, cornered);
    if (!cornered && runs.size() < 2) {
      addWay(made, way);
      continue;
    }
    // Between the run and the one after it.
    struct Corner {
      float cut = 0.0f, reach = 0.0f;
    };
    std::vector<Corner> corners(runs.size());
    const size_t count = way.closed ? runs.size() : runs.size() - 1;
    // A run is shared by the corners at its ends.
    const auto room = [&](size_t run) {
      const bool alone = !way.closed && (run == 0 || run + 1 == runs.size());
      return runs[run].length * (alone ? 1.0f : 0.5f);
    };
    for (size_t i = 0; i < count; ++i) {
      const size_t next = (i + 1) % runs.size();
      const PhVector2f in = runs[i].sides.back().arrives(),
                       out = runs[next].sides.front().leaves();
      const float turn = std::abs(
          std::atan2(in.x() * out.y() - in.y() * out.x(), in.dot(out)));
      const float half = std::tan(turn * 0.5f);
      if (!(half > 0.0f) || half > 1e4f) // back again
        continue;
      corners[i].cut =
          std::min({alongSides ? radius : radius * half, room(i), room(next)});
      corners[i].reach =
          corners[i].cut * (alongSides
                                ? 0.5522847f
                                : 4.0f / 3.0f * std::tan(turn * 0.25f) / half);
    }
    Way result;
    result.closed = way.closed;
    std::vector<std::vector<Side>> parts(runs.size());
    for (size_t i = 0; i < runs.size(); ++i) {
      const float before = corners[(i + runs.size() - 1) % runs.size()].cut;
      const float after = corners[i].cut;
      parts[i] = before > 0.0f || after > 0.0f
                     ? partOf(runs[i].sides, before, runs[i].length - after)
                     : runs[i].sides;
    }
    // Where nothing is left of a run, the corners meet on it.
    const auto place = [&](size_t run, bool end) {
      if (!parts[run].empty())
        return end ? std::pair(parts[run].back().p[3],
                               parts[run].back().arrives())
                   : std::pair(parts[run].front().p[0],
                               parts[run].front().leaves());
      const float far = corners[(run + runs.size() - 1) % runs.size()].cut;
      float behind = 0.0f;
      for (const Side &side : runs[run].sides) {
        if (far <= behind + side.length || &side == &runs[run].sides.back()) {
          const float t = side.after(far - behind);
          const Side rest = t < 0.5f ? side.part(t, 1.0f) : side.part(0.0f, t);
          return t < 0.5f ? std::pair(rest.p[0], rest.leaves())
                          : std::pair(rest.p[3], rest.arrives());
        }
        behind += side.length;
      }
      return std::pair(runs[run].sides.back().p[3],
                       runs[run].sides.back().arrives());
    };
    for (size_t i = 0; i < runs.size(); ++i) {
      std::ranges::copy(parts[i], std::back_inserter(result.sides));
      if (i >= count || !(corners[i].cut > 0.0f))
        continue;
      const auto [from, in] = place(i, true);
      const auto [to, out] = place((i + 1) % runs.size(), false);
      Side round;
      round.curve = true;
      round.p = {from, PhVector2f(from + in * corners[i].reach),
                 PhVector2f(to - out * corners[i].reach), to};
      round.measure();
      result.sides.push_back(round);
    }
    addWay(made, result);
  }
  return made;
}

PhVectorPath PhPathEdits::grown(const PhVectorPath &path, float by,
                                PhOutlines::Pen::Join join, float miterLimit,
                                float tolerance) {
  if (by == 0.0f || !std::isfinite(by))
    return path;
  PhVectorPath made;
  for (const Way &way : waysOf(path))
    if (!way.closed)
      addWay(made, way);
  PhOutlines::Pen pen;
  pen.join = join;
  pen.miterLimit = miterLimit;
  pen.tolerance = tolerance;
  addRings(made, PhOutlines::grown(
                     PhOutlines::enclosed(ringsOf(path, tolerance)), by, pen));
  return made;
}

PhVectorPath PhPathEdits::restless(const PhVectorPath &path,
                                   const Restless &how) {
  if (!(how.amount > 0.0f) || !(how.spacing > 0.0f) ||
      !std::isfinite(how.amount) || !std::isfinite(how.phase))
    return path;
  const std::vector<Way> ways = waysOf(path);
  float all = 0.0f;
  for (const Way &way : ways)
    all += way.length();
  if (!std::isfinite(all))
    return path;
  const float spacing =
      std::max(how.spacing, all / static_cast<float>(kMostPoints));

  PhVectorPath made;
  uint64_t point = mixed(static_cast<uint64_t>(static_cast<int64_t>(how.seed)));
  for (const Way &way : ways) {
    bool cornered = false;
    const std::vector<Run> runs = runsOf(way, cornered);
    // From one point to the next.
    struct Piece {
      PhVector2f from, leaves, arrives, to;
    };
    std::vector<Piece> pieces;
    for (const Run &run : runs) {
      const int least = way.closed && runs.size() < 3 ? 3 : 1;
      const int count =
          std::clamp(static_cast<int>(std::lround(run.length / spacing)), least,
                     kMostPoints);
      const float each = run.length / static_cast<float>(count);
      for (int i = 0; i < count; ++i) {
        const float from = each * static_cast<float>(i);
        const std::vector<Side> sides = partOf(
            run.sides, from,
            i + 1 == count ? run.length : each * static_cast<float>(i + 1));
        if (sides.empty())
          continue;
        Piece piece{sides.front().p[0], {}, {}, sides.back().p[3]};
        if (sides.size() == 1 && sides.front().curve) {
          piece.leaves = PhVector2f(sides.front().p[1] - piece.from);
          piece.arrives = PhVector2f(sides.front().p[2] - piece.to);
        } else {
          const float reach = each / 3.0f;
          piece.leaves = PhVector2f(sides.front().leaves() * reach);
          piece.arrives = PhVector2f(sides.back().arrives() * -reach);
        }
        pieces.push_back(piece);
      }
    }
    if (pieces.empty())
      continue;
    std::vector<PhVector2f> off(pieces.size() + 1);
    for (PhVector2f &each : off)
      each = PhVector2f(wander(point = mixed(point), how.phase) * how.amount);
    if (way.closed)
      off.back() = off.front();
    made.moveTo(PhVector2f(pieces.front().from + off.front()));
    for (size_t i = 0; i < pieces.size(); ++i) {
      const PhVector2f from(pieces[i].from + off[i]),
          to(pieces[i].to + off[i + 1]);
      if (how.smooth)
        made.cubicTo(PhVector2f(from + pieces[i].leaves),
                     PhVector2f(to + pieces[i].arrives), to);
      else
        made.lineTo(to);
    }
    if (way.closed)
      made.close();
  }
  return made;
}

PhVectorPath PhPathEdits::combined(std::span<const PhVectorPath> paths,
                                   Operation operation, float tolerance) {
  std::vector<Outline> made;
  bool first = true;
  const auto add = [&](std::vector<Outline> rings) {
    std::ranges::move(rings, std::back_inserter(made));
  };
  std::vector<Outline> taken; // of all but the first
  for (const PhVectorPath &path : paths) {
    std::vector<Outline> rings = PhOutlines::enclosed(ringsOf(path, tolerance));
    if (first || operation == Operation::Union ||
        operation == Operation::Exclude)
      add(std::move(rings));
    else if (operation == Operation::Intersect)
      made = PhOutlines::common(made, rings);
    else
      std::ranges::move(rings, std::back_inserter(taken));
    first = false;
  }
  if (operation == Operation::Union)
    made = PhOutlines::enclosed(made);
  else if (operation == Operation::Exclude)
    made = PhOutlines::enclosed(made, PhOutlines::Rule::EvenOdd);
  else if (!taken.empty())
    made = PhOutlines::without(made, PhOutlines::enclosed(taken));
  PhVectorPath path;
  addRings(path, made);
  return path;
}

void PhPathEdits::append(PhVectorPath &to, const PhVectorPath &path,
                         const PhVectorTransform &places) {
  to.steps.insert(to.steps.end(), path.steps.begin(), path.steps.end());
  to.points.reserve(to.points.size() + path.points.size());
  for (const PhVector2f &point : path.points)
    to.points.push_back(PhVectorTransforms::moved(places, point));
}

struct PhPathEdits::Along::Road {
  Way way;
  std::vector<float> upTo; // what is behind at the end of each side
};

PhPathEdits::Along::Along(const PhVectorPath &path) {
  std::vector<Way> ways = waysOf(path);
  if (ways.empty())
    return;
  auto road = std::make_shared<Road>();
  road->way = std::move(ways.front());
  float behind = 0.0f;
  for (const Side &side : road->way.sides)
    road->upTo.push_back(behind += side.length);
  if (std::isfinite(behind))
    _road = std::move(road);
}

float PhPathEdits::Along::length() const {
  return _road ? _road->upTo.back() : 0.0f;
}
bool PhPathEdits::Along::isClosed() const { return _road && _road->way.closed; }

PhPathEdits::Along::Place PhPathEdits::Along::at(float far) const {
  if (!_road || !std::isfinite(far))
    return {};
  const std::vector<Side> &sides = _road->way.sides;
  const float whole = length();
  if (isClosed()) {
    far = std::fmod(far, whole);
    if (far < 0.0f)
      far += whole;
  } else if (far < 0.0f) {
    const PhVector2f way = sides.front().leaves();
    return {PhVector2f(sides.front().p[0] + way * far), way};
  } else if (far > whole) {
    const PhVector2f way = sides.back().arrives();
    return {PhVector2f(sides.back().p[3] + way * (far - whole)), way};
  }
  const auto next = std::ranges::upper_bound(_road->upTo, far);
  const size_t i = std::min(static_cast<size_t>(next - _road->upTo.begin()),
                            sides.size() - 1);
  const Side &side = sides[i];
  const float t = side.after(far - (i > 0 ? _road->upTo[i - 1] : 0.0f));
  return {side.at(t), side.way(t)};
}
