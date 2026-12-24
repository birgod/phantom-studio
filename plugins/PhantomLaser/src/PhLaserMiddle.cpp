#include "PhLaserMiddle.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <unordered_map>
#include <utility>

// The middle is taken from triangles between the outlines' points. One with a
// single side on an outline lies across the line, and the middles of its other
// two sides are places of the way; one with none is where ways meet, and one
// with two is an end. Then what only leads into a corner is taken away, and
// where ways meet they are made as straight as they come.

namespace {

using PhOutlines::Outline;

// All lengths are in widths of the part, on average, unless said otherwise.
constexpr float kStep = 0.25f;       // between points of an outline
constexpr float kMostPoints = 12000; // of a part; more is drawn around
constexpr float kOff = 0.02f;        // how far a way may be off its curve
// How far something has to stand out to be a line of its own, in radii of what
// it stands out from. A corner of 45 degrees does by 1.6.
constexpr float kStandsOut = 2.2f;
// Less will do for what is still wide where it ends, as no corner is.
constexpr float kWide = 0.35f;
constexpr float kWideStandsOut = 0.4f;
// And a corner that a way goes round; one of 90 degrees does by 0.41.
constexpr float kCorner = 0.25f;
// What is a line: so much longer than wide where it is widest, which is no more
// than so many times as wide as half of it is at most. The longer it is, the
// less that says, by one for so many times its width.
constexpr float kLong = 1.6f;
constexpr float kEven = 1.5f;
constexpr float kLonger = 8.0f;
// And not round: how much more there is around it than around a disc as large,
// squared. A square has 1.27, and one twice as long as wide 1.43.
constexpr float kRound = 1.38f;
// With a hole, which is a third as wide as all of it at least.
constexpr float kHollow = 2.0f;

constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();

float cross(const PhVector2f &a, const PhVector2f &b) {
  return a.x() * b.y() - a.y() * b.x();
}
float apart(const PhVector2f &a, const PhVector2f &b) {
  return PhVector2f(a - b).norm();
}

float areaOf(const Outline &outline) {
  if (outline.empty())
    return 0.0f;
  // From one of its points, or what is far from the origin loses its digits.
  const PhVector2f origin = outline.front();
  float area = 0.0f;
  for (size_t i = 0; i < outline.size(); ++i)
    area += cross(PhVector2f(outline[i] - origin),
                  PhVector2f(outline[(i + 1) % outline.size()] - origin));
  return area * 0.5f;
}
float lengthOf(const std::vector<PhVector2f> &points, bool closed) {
  float length = 0.0f;
  for (size_t i = 1; i < points.size(); ++i)
    length += apart(points[i - 1], points[i]);
  if (closed && points.size() > 1)
    length += apart(points.back(), points.front());
  return length;
}

// Each outline that is around something, with the holes in it.
std::vector<std::vector<Outline>> partsOf(std::span<const Outline> outlines) {
  std::vector<float> areas;
  float largest = 0.0f;
  for (const Outline &outline : outlines) {
    areas.push_back(areaOf(outline));
    if (std::abs(areas.back()) > std::abs(largest))
      largest = areas.back();
  }
  std::vector<std::vector<Outline>> parts;
  std::vector<std::pair<PhOutlines::Inside, float>> around;
  for (size_t i = 0; i < outlines.size(); ++i)
    if (areas[i] * largest > 0.0f) {
      parts.push_back({outlines[i]});
      around.emplace_back(PhOutlines::Inside({&outlines[i], 1}),
                          std::abs(areas[i]));
    }
  for (size_t i = 0; i < outlines.size(); ++i) {
    if (!(areas[i] * largest < 0.0f))
      continue;
    size_t best = parts.size();
    for (size_t k = 0; k < parts.size(); ++k)
      if (around[k].second > std::abs(areas[i]) &&
          (best == parts.size() || around[k].second < around[best].second) &&
          around[k].first.contains(
              PhVector2f((outlines[i][0] + outlines[i][1]) * 0.5f)))
        best = k;
    if (best < parts.size())
      parts[best].push_back(outlines[i]);
  }
  return parts;
}

// Places and which of them are next to each other.
struct Web {
  struct Place {
    PhVector2f at;
    float radius = 0.0f; // of what is around it
    std::array<uint32_t, 3> next{kNone, kNone, kNone};
    bool corner = false; // where something led into a corner
    bool gone = false;

    int count() const {
      return static_cast<int>(
          std::ranges::count_if(next, [](uint32_t n) { return n != kNone; }));
    }
  };
  std::vector<Place> places;

  void link(uint32_t a, uint32_t b) {
    for (const auto &[from, to] : {std::pair{a, b}, std::pair{b, a}})
      if (const auto free = std::ranges::find(places[from].next, kNone);
          free != places[from].next.end())
        *free = to;
  }
  void remove(uint32_t at) {
    for (uint32_t &next : places[at].next)
      if (next != kNone) {
        std::ranges::replace(places[next].next, at, kNone);
        next = kNone;
      }
    places[at].gone = true;
  }
  // From `at` by way of `next` to where it ends, meets others or is back.
  std::vector<uint32_t> follow(uint32_t at, uint32_t next) const {
    std::vector<uint32_t> way = {at};
    while (next != kNone) {
      const uint32_t before = way.back();
      way.push_back(next);
      if (next == at || places[next].count() != 2)
        break;
      const auto &on = places[next].next;
      const auto to = std::ranges::find_if(
          on, [&](uint32_t n) { return n != kNone && n != before; });
      next = to == on.end() ? kNone : *to;
    }
    return way;
  }
  float lengthOf(const std::vector<uint32_t> &way) const {
    float length = 0.0f;
    for (size_t i = 1; i < way.size(); ++i)
      length += apart(places[way[i - 1]].at, places[way[i]].at);
    return length;
  }
};

// Triangles, and which are beside which. Side k of one goes from its corner k
// to the next, and all go round the same way.
class Mesh {
public:
  using Place = std::array<double, 2>;
  using Three = std::array<uint32_t, 3>;

  explicit Mesh(const PhOutlines::Triangles &made) {
    _places.reserve(made.points.size());
    for (const PhVector2f &p : made.points)
      _places.push_back({p.x(), p.y()});
    const size_t count = made.indices.size() / 3;
    corners.resize(count);
    beside.assign(count, {kNone, kNone, kNone});
    std::unordered_map<uint64_t, uint32_t> open;
    open.reserve(made.indices.size());
    for (uint32_t t = 0; t < count; ++t)
      for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t a = made.indices[t * 3 + k],
                       b = made.indices[t * 3 + (k + 1) % 3];
        corners[t][k] = a;
        if (const auto other = open.find((uint64_t{b} << 32) | a);
            other != open.end()) {
          beside[t][k] = other->second / 3;
          beside[other->second / 3][other->second % 3] = t;
          open.erase(other);
        } else {
          open.emplace((uint64_t{a} << 32) | b, t * 3 + k);
        }
      }
    for (uint32_t side = 0; side < count * 3; ++side)
      _open.push_back(side);
    makeEven();
  }

  // Has no side on an outline longer than that.
  // ⚠️ Points that were on the outlines before there were triangles would be
  // in long thin ones, which it takes the square of their number to undo.
  void divide(double step) {
    for (bool any = true; any;) {
      any = false;
      const auto count = static_cast<uint32_t>(corners.size());
      for (uint32_t t = 0; t < count; ++t)
        for (uint32_t k = 0; k < 3; ++k)
          if (beside[t][k] == kNone && length(t, k) > step) {
            split(t, k);
            any = true;
            break; // it is another one now
          }
      makeEven();
    }
  }

  PhVector2f at(uint32_t t, uint32_t k) const {
    const Place &place = _places[corners[t][k % 3]];
    return {static_cast<float>(place[0]), static_cast<float>(place[1])};
  }
  // Which side of the one beside it that is.
  uint32_t across(uint32_t t, uint32_t k) const {
    const uint32_t o = beside[t][k];
    if (o != kNone && o != t)
      for (uint32_t j = 0; j < 3; ++j)
        if (beside[o][j] == t && corners[o][j] == corners[t][(k + 1) % 3])
          return j;
    return kNone;
  }

  std::vector<Three> corners, beside;

private:
  double length(uint32_t t, uint32_t k) const {
    const Place &a = _places[corners[t][k]],
                &b = _places[corners[t][(k + 1) % 3]];
    return std::hypot(b[0] - a[0], b[1] - a[1]);
  }
  static double twice(const Place &a, const Place &b, const Place &c) {
    return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
  }
  // What was beside `from` over the side that starts at `first` is now beside
  // another.
  void move(uint32_t t, uint32_t from, uint32_t first, uint32_t to) {
    if (t == kNone)
      return;
    for (uint32_t k = 0; k < 3; ++k)
      if (beside[t][k] == from && corners[t][k] == first)
        beside[t][k] = to;
  }

  void split(uint32_t t, uint32_t k) {
    const uint32_t a = corners[t][k], b = corners[t][(k + 1) % 3],
                   c = corners[t][(k + 2) % 3];
    const uint32_t bc = beside[t][(k + 1) % 3], ca = beside[t][(k + 2) % 3];
    const auto middle = static_cast<uint32_t>(_places.size());
    _places.push_back({(_places[a][0] + _places[b][0]) * 0.5,
                       (_places[a][1] + _places[b][1]) * 0.5});
    const auto other = static_cast<uint32_t>(corners.size());
    corners[t] = {a, middle, c};
    beside[t] = {kNone, other, ca};
    corners.push_back({middle, b, c});
    beside.push_back({kNone, bc, t});
    move(bc, t, c, other);
    _open.insert(_open.end(), {t * 3 + 1, t * 3 + 2, other * 3 + 1});
  }

  // So that they lie across a line and not along it: turns a side that two of
  // them share about where a corner of one is within the circle through those
  // of the other.
  void makeEven() {
    // Each turn makes them more even, so it ends. That this takes long is for
    // outlines that nobody draws.
    size_t left = corners.size() * 300;
    while (!_open.empty()) {
      const uint32_t t = _open.back() / 3, k = _open.back() % 3;
      _open.pop_back();
      const uint32_t j = across(t, k);
      if (j == kNone)
        continue;
      const uint32_t o = beside[t][k];
      const uint32_t a = corners[t][k], b = corners[t][(k + 1) % 3],
                     c = corners[t][(k + 2) % 3], d = corners[o][(j + 2) % 3];
      if (!isBetterTurned(_places[a], _places[b], _places[c], _places[d]))
        continue;
      if (left-- == 0) {
        _open.clear();
        return;
      }
      const uint32_t bc = beside[t][(k + 1) % 3], ca = beside[t][(k + 2) % 3],
                     ad = beside[o][(j + 1) % 3], db = beside[o][(j + 2) % 3];
      corners[t] = {a, d, c};
      beside[t] = {ad, o, ca};
      corners[o] = {d, b, c};
      beside[o] = {db, bc, t};
      move(ad, o, d, t);
      move(bc, t, c, o);
      _open.insert(_open.end(), {t * 3, t * 3 + 2, o * 3, o * 3 + 1});
    }
  }
  // The side from a to b, with c on one side of it and d on the other.
  static bool isBetterTurned(const Place &a, const Place &b, const Place &c,
                             const Place &d) {
    // The two angles across from it, together more than half a turn.
    const double sinC = twice(c, a, b), sinD = twice(d, b, a);
    const double cosC =
        (a[0] - c[0]) * (b[0] - c[0]) + (a[1] - c[1]) * (b[1] - c[1]);
    const double cosD =
        (a[0] - d[0]) * (b[0] - d[0]) + (a[1] - d[1]) * (b[1] - d[1]);
    const double size = std::hypot(sinC, cosC) * std::hypot(sinD, cosD);
    return sinC * cosD + cosC * sinD < -1e-7 * size &&
           // Both stay the way round they are.
           twice(a, d, c) > 0.0 && twice(d, b, c) > 0.0;
  }

  std::vector<Place> _places;
  std::vector<uint32_t> _open; // sides to look at, three to a triangle
};

Web webOf(const Mesh &mesh) {
  Web web;
  const auto count = static_cast<uint32_t>(mesh.corners.size());
  std::vector<Mesh::Three> places(count, {kNone, kNone, kNone});
  for (uint32_t t = 0; t < count; ++t) {
    const std::array<PhVector2f, 3> p = {mesh.at(t, 0), mesh.at(t, 1),
                                         mesh.at(t, 2)};
    std::array<uint32_t, 3> inner{};
    uint32_t inners = 0, last = 0;
    for (uint32_t k = 0; k < 3; ++k) {
      const uint32_t j = mesh.across(t, k);
      if (j == kNone)
        continue;
      const PhVector2f middle((p[k] + p[(k + 1) % 3]) * 0.5f);
      uint32_t &place = places[t][k];
      if (place == kNone) {
        place = static_cast<uint32_t>(web.places.size());
        places[mesh.beside[t][k]][j] = place;
        web.places.push_back({middle, apart(p[k], middle)});
      }
      // A side that lies askew is longer than the line is wide.
      float &radius = web.places[place].radius;
      radius = std::min(radius, apart(p[(k + 2) % 3], middle));
      inner[inners++] = place;
      last = k;
    }
    if (inners == 2) {
      web.link(inner[0], inner[1]);
    } else if (inners == 1) {
      web.places.push_back({p[(last + 2) % 3], 0.0f});
      web.link(inner[0], static_cast<uint32_t>(web.places.size() - 1));
    } else if (inners == 3) {
      // As far from all three points, or in the middle of the longest side
      // where that is outside of it.
      std::array<float, 3> weight{};
      float all = 0.0f;
      for (size_t k = 0; k < 3; ++k) {
        const PhVector2f a(p[(k + 1) % 3] - p[k]), b(p[(k + 2) % 3] - p[k]);
        const float opposite = PhVector2f(a - b).squaredNorm();
        weight[k] = std::max(
            opposite * (a.squaredNorm() + b.squaredNorm() - opposite), 0.0f);
        all += weight[k];
      }
      PhVector2f at((p[0] + p[1] + p[2]) * (1.0f / 3.0f));
      if (all > 0.0f)
        at = PhVector2f(
            (p[0] * weight[0] + p[1] * weight[1] + p[2] * weight[2]) *
            (1.0f / all));
      const float radius =
          std::min({apart(at, p[0]), apart(at, p[1]), apart(at, p[2])});
      web.places.push_back({at, radius});
      for (const uint32_t each : inner)
        web.link(each, static_cast<uint32_t>(web.places.size() - 1));
    }
  }
  return web;
}

// Takes away what only leads into a corner, or to a bend of an outline.
void prune(Web &web) {
  struct Spur {
    std::vector<uint32_t> way;
    float out; // of what it comes from, in radii of that
  };
  while (true) {
    std::vector<Spur> spurs;
    for (uint32_t i = 0; i < web.places.size(); ++i) {
      if (web.places[i].gone || web.places[i].count() != 1)
        continue;
      const auto &next = web.places[i].next;
      auto way = web.follow(i, *std::ranges::find_if(next, [](uint32_t n) {
                              return n != kNone;
                            }));
      const Web::Place &from = web.places[way.back()];
      if (from.count() < 3)
        continue; // all there is
      const float out = web.lengthOf(way) + web.places[i].radius - from.radius;
      const bool isWide = web.places[i].radius > kWide * from.radius;
      if (out <= (isWide ? kWideStandsOut : kStandsOut) * from.radius)
        spurs.push_back({std::move(way), out / std::max(from.radius, 1e-6f)});
    }
    if (spurs.empty())
      return;
    for (const Spur &spur : spurs) {
      web.places[spur.way.back()].corner |= spur.out >= kCorner;
      for (size_t i = 0; i + 1 < spur.way.size(); ++i)
        web.remove(spur.way[i]);
    }
  }
}

// Where the line gets narrower, its middle goes to and fro with the points of
// one side and the other.
void smooth(std::vector<PhVector2f> &points, bool closed) {
  const size_t count = points.size();
  if (count < 4)
    return;
  std::vector<PhVector2f> before;
  for (int pass = 0; pass < 3; ++pass) {
    before = points;
    for (size_t i = closed ? 0 : 1; i < (closed ? count : count - 1); ++i)
      points[i] =
          PhVector2f(before[(i + count - 1) % count] * 0.25f +
                     before[i] * 0.5f + before[(i + 1) % count] * 0.25f);
  }
}

// Without the points that a line does well enough without.
void thin(std::vector<PhVector2f> &points, float off) {
  if (points.size() < 3)
    return;
  std::vector<bool> stays(points.size(), false);
  stays.front() = stays.back() = true;
  std::vector<std::pair<size_t, size_t>> open = {{0, points.size() - 1}};
  while (!open.empty()) {
    const auto [from, to] = open.back();
    open.pop_back();
    const PhVector2f along(points[to] - points[from]);
    const float length = along.squaredNorm();
    float most = off;
    size_t at = from;
    for (size_t i = from + 1; i < to; ++i) {
      const PhVector2f there(points[i] - points[from]);
      const float t = length > 0.0f
                          ? std::clamp(there.dot(along) / length, 0.0f, 1.0f)
                          : 0.0f;
      if (const float away = PhVector2f(there - along * t).norm();
          away > most) {
        most = away;
        at = i;
      }
    }
    if (at == from)
      continue;
    stays[at] = true;
    open.push_back({from, at});
    open.push_back({at, to});
  }
  size_t kept = 0;
  for (size_t i = 0; i < points.size(); ++i)
    if (stays[i])
      points[kept++] = points[i];
  points.resize(kept);
}

// A place so far along a way, and the first of its points after that.
std::pair<PhVector2f, size_t> along(const std::vector<PhVector2f> &way,
                                    float length) {
  for (size_t i = 1; i < way.size(); ++i) {
    const float step = apart(way[i - 1], way[i]);
    if (step > length)
      return {PhVector2f(way[i - 1] + (way[i] - way[i - 1]) * (length / step)),
              i};
    length -= step;
  }
  return {way.back(), way.size()};
}
void cutStart(std::vector<PhVector2f> &way, float length) {
  const auto [at, next] = along(way, length);
  way.erase(way.begin(), way.begin() + static_cast<std::ptrdiff_t>(next));
  way.insert(way.begin(), at);
}

// How far it is from a place to the outlines.
float reach(const std::vector<Outline> &part, const PhVector2f &from,
            const PhVector2f &way) {
  float nearest = std::numeric_limits<float>::max();
  for (const Outline &outline : part)
    for (size_t i = 0; i < outline.size(); ++i) {
      const PhVector2f a(outline[i] - from);
      const PhVector2f side(outline[(i + 1) % outline.size()] - outline[i]);
      const float across = cross(way, side);
      if (across == 0.0f)
        continue;
      const float t = cross(a, side) / across, s = cross(a, way) / across;
      if (t > 0.0f && s >= 0.0f && s <= 1.0f)
        nearest = std::min(nearest, t);
    }
  return nearest;
}

// Where ways meet, or one goes round a corner.
struct Knot {
  PhVector2f at;
  float radius = 0.0f;
};
struct Branch {
  std::vector<PhVector2f> points;
  // The knots it goes between; kNone where it ends, or goes round.
  std::array<uint32_t, 2> knots{kNone, kNone};
  std::array<float, 2> radius{0.0f, 0.0f}; // at an end
  bool closed = false;
};

// Knots that lie in each other are one.
void gather(const Web &web, std::vector<Knot> &knots,
            std::vector<Branch> &branches) {
  const auto count = static_cast<uint32_t>(web.places.size());
  std::vector<uint32_t> knotOf(count, kNone);
  std::vector<uint32_t> starts;
  for (uint32_t i = 0; i < count; ++i) {
    const Web::Place &place = web.places[i];
    if (place.gone)
      continue;
    if (place.count() == 3 || (place.count() == 2 && place.corner)) {
      knotOf[i] = static_cast<uint32_t>(starts.size());
      starts.push_back(i);
    }
  }
  // To the next knot or end, over what is no corner.
  std::vector<std::vector<uint32_t>> ways;
  const auto trace = [&](uint32_t from, uint32_t next) {
    std::vector<uint32_t> way = {from};
    while (next != kNone) {
      const uint32_t before = way.back();
      way.push_back(next);
      if (next == from || knotOf[next] != kNone)
        break;
      uint32_t to = kNone;
      for (const uint32_t n : web.places[next].next)
        if (n != kNone && n != before)
          to = n;
      next = to;
    }
    return way;
  };
  std::vector<bool> seen(count, false);
  const auto take = [&](std::vector<uint32_t> way) {
    for (const uint32_t each : way)
      seen[each] = true;
    ways.push_back(std::move(way));
  };
  for (const uint32_t start : starts)
    for (const uint32_t next : web.places[start].next) {
      if (next == kNone || (knotOf[next] == kNone && seen[next]))
        continue;
      if (knotOf[next] != kNone && next < start)
        continue; // taken from there
      take(trace(start, next));
    }
  for (const bool ends : {true, false})
    for (uint32_t i = 0; i < count; ++i)
      if (!web.places[i].gone && !seen[i] && knotOf[i] == kNone &&
          web.places[i].count() == (ends ? 1 : 2))
        take(trace(i, *std::ranges::find_if(web.places[i].next, [](uint32_t n) {
                     return n != kNone;
                   })));

  std::vector<uint32_t> group(starts.size());
  std::iota(group.begin(), group.end(), 0u);
  const auto root = [&](uint32_t of) {
    while (group[of] != of)
      of = group[of] = group[group[of]];
    return of;
  };
  std::vector<bool> within(ways.size(), false);
  for (size_t i = 0; i < ways.size(); ++i) {
    const uint32_t a = ways[i].front(), b = ways[i].back();
    if (a == b || knotOf[a] == kNone || knotOf[b] == kNone ||
        web.lengthOf(ways[i]) >
            std::max(web.places[a].radius, web.places[b].radius))
      continue;
    within[i] = true;
    group[root(knotOf[a])] = root(knotOf[b]);
  }
  std::vector<uint32_t> number(starts.size(), kNone), members;
  for (uint32_t i = 0; i < starts.size(); ++i) {
    uint32_t &of = number[root(i)];
    if (of == kNone) {
      of = static_cast<uint32_t>(knots.size());
      knots.push_back({{0.0f, 0.0f}, 0.0f});
      members.push_back(0);
    }
    const Web::Place &place = web.places[starts[i]];
    knots[of].at += place.at;
    knots[of].radius = std::max(knots[of].radius, place.radius);
    ++members[of];
  }
  for (size_t i = 0; i < knots.size(); ++i)
    knots[i].at *= 1.0f / static_cast<float>(members[i]);

  for (size_t i = 0; i < ways.size(); ++i) {
    if (within[i])
      continue;
    Branch branch;
    for (const uint32_t each : ways[i])
      branch.points.push_back(web.places[each].at);
    const uint32_t ends[2] = {ways[i].front(), ways[i].back()};
    for (size_t k = 0; k < 2; ++k) {
      if (knotOf[ends[k]] != kNone) {
        branch.knots[k] = number[root(knotOf[ends[k]])];
        (k == 0 ? branch.points.front() : branch.points.back()) =
            knots[branch.knots[k]].at;
      } else {
        branch.radius[k] = web.places[ends[k]].radius;
      }
    }
    if (ends[0] == ends[1] && branch.knots[0] == kNone) {
      branch.closed = true;
      branch.points.pop_back();
    }
    smooth(branch.points, branch.closed);
    branches.push_back(std::move(branch));
  }
}

// Has the ways come to a knot as they go some way off from it, for in it the
// middle gives way to the side where another one leaves.
void straighten(std::vector<Knot> &knots, std::vector<Branch> &branches) {
  struct Sum {
    float xx = 0.0f, xy = 0.0f, yy = 0.0f, x = 0.0f, y = 0.0f;
  };
  std::vector<Sum> sums(knots.size());
  for (Branch &branch : branches) {
    const float length = lengthOf(branch.points, false);
    float cut[2] = {0.0f, 0.0f};
    for (size_t k = 0; k < 2; ++k)
      if (branch.knots[k] != kNone)
        cut[k] = knots[branch.knots[k]].radius * 1.2f;
    // No more of it than leaves something to go by.
    const float share =
        std::min(1.0f, length * 0.6f / std::max(cut[0] + cut[1], 1e-6f));
    for (size_t k = 0; k < 2; ++k) {
      if (branch.knots[k] != kNone) {
        const Knot &knot = knots[branch.knots[k]];
        cutStart(branch.points, cut[k] * share);
        const PhVector2f from = branch.points.front();
        const float rest = lengthOf(branch.points, false);
        const PhVector2f to =
            along(branch.points,
                  std::min(knot.radius,
                           branch.knots[1 - k] != kNone ? rest * 0.5f : rest))
                .first;
        PhVector2f way(to - from);
        if (const float norm = way.norm(); norm > 1e-6f) {
          way *= 1.0f / norm;
          Sum &sum = sums[branch.knots[k]];
          const PhVector2f q(from - knot.at);
          const float xx = 1.0f - way.x() * way.x(), xy = -way.x() * way.y(),
                      yy = 1.0f - way.y() * way.y();
          sum.xx += xx;
          sum.xy += xy;
          sum.yy += yy;
          sum.x += xx * q.x() + xy * q.y();
          sum.y += xy * q.x() + yy * q.y();
        }
      }
      std::ranges::reverse(branch.points);
    }
  }
  // Where all of them would meet, or as near as they come to it.
  for (size_t i = 0; i < knots.size(); ++i) {
    Sum &sum = sums[i];
    constexpr float kStays = 0.03f;
    sum.xx += kStays;
    sum.yy += kStays;
    const float whole = sum.xx * sum.yy - sum.xy * sum.xy;
    PhVector2f move((sum.x * sum.yy - sum.y * sum.xy) / whole,
                    (sum.y * sum.xx - sum.x * sum.xy) / whole);
    if (const float far = move.norm(); far > knots[i].radius)
      move *= knots[i].radius / far;
    knots[i].at += move;
  }
  for (Branch &branch : branches) {
    if (branch.knots[0] != kNone)
      branch.points.insert(branch.points.begin(), knots[branch.knots[0]].at);
    if (branch.knots[1] != kNone)
      branch.points.push_back(knots[branch.knots[1]].at);
  }
}

// Has the ways end where the line does, and not by half its width before.
void lengthen(std::vector<Branch> &branches, const std::vector<Outline> &part) {
  for (Branch &branch : branches)
    for (size_t k = 0; k < 2; ++k) {
      std::ranges::reverse(branch.points);
      const size_t end = 1 - k; // it is at the front now
      const float radius = branch.radius[end];
      if (branch.closed || branch.knots[end] != kNone || radius <= 0.0f ||
          branch.points.size() < 2)
        continue;
      const PhVector2f tip = branch.points.front();
      const float length = lengthOf(branch.points, false);
      // The very end leans to one of its corners.
      const float back = std::min(radius, length * 0.3f);
      const PhVector2f base = along(branch.points, back).first;
      PhVector2f way(
          base -
          along(branch.points, std::min(back + radius * 1.5f, length)).first);
      const float norm = way.norm();
      if (norm < 1e-6f)
        continue;
      way *= 1.0f / norm;
      const float far = reach(part, base, way);
      if (far > apart(base, tip) + radius * 1.8f)
        continue;
      cutStart(branch.points, back);
      branch.points.insert(branch.points.begin(), PhVector2f(base + way * far));
    }
}

// As few ways as there can be: at a knot one goes on as the one that is most
// straight on from it.
std::vector<PhLaserWay> joined(std::vector<Branch> branches, size_t knotCount) {
  struct End {
    size_t branch, side;
  };
  std::vector<std::vector<End>> at(knotCount);
  std::vector<std::array<std::optional<End>, 2>> goesOn(branches.size());
  for (size_t i = 0; i < branches.size(); ++i)
    for (size_t k = 0; k < 2; ++k)
      if (branches[i].knots[k] != kNone && branches[i].points.size() > 1)
        at[branches[i].knots[k]].push_back({i, k});
  const auto leaves = [&](const End &end) {
    const auto &points = branches[end.branch].points;
    const PhVector2f way(end.side == 0 ? PhVector2f(points[1] - points[0])
                                       : PhVector2f(points[points.size() - 2] -
                                                    points[points.size() - 1]));
    return PhVector2f(way * (1.0f / std::max(way.norm(), 1e-6f)));
  };
  for (std::vector<End> &ends : at)
    while (ends.size() > 1) {
      size_t one = 0, other = 1;
      float best = 2.0f;
      for (size_t a = 0; a < ends.size(); ++a)
        for (size_t b = a + 1; b < ends.size(); ++b)
          if (const float turn = leaves(ends[a]).dot(leaves(ends[b]));
              turn < best) {
            best = turn;
            one = a;
            other = b;
          }
      goesOn[ends[one].branch][ends[one].side] = ends[other];
      goesOn[ends[other].branch][ends[other].side] = ends[one];
      ends.erase(ends.begin() + static_cast<std::ptrdiff_t>(other));
      ends.erase(ends.begin() + static_cast<std::ptrdiff_t>(one));
    }

  std::vector<PhLaserWay> ways;
  std::vector<bool> taken(branches.size(), false);
  const auto walk = [&](size_t first, size_t side) {
    PhLaserWay way;
    End end{first, side};
    while (!taken[end.branch]) {
      taken[end.branch] = true;
      auto points = branches[end.branch].points;
      if (end.side == 1)
        std::ranges::reverse(points);
      way.points.insert(way.points.end(),
                        points.begin() + (way.points.empty() ? 0 : 1),
                        points.end());
      const auto &next = goesOn[end.branch][1 - end.side];
      if (!next)
        break;
      end = *next;
      if (end.branch == first && end.side == side) {
        way.closed = true;
        way.points.pop_back();
      }
    }
    ways.push_back(std::move(way));
  };
  for (size_t i = 0; i < branches.size(); ++i) {
    if (branches[i].closed) {
      taken[i] = true;
      ways.push_back({std::move(branches[i].points), true});
    }
    for (size_t k = 0; k < 2; ++k)
      if (!taken[i] && !goesOn[i][k])
        walk(i, k);
  }
  for (size_t i = 0; i < branches.size(); ++i)
    if (!taken[i])
      walk(i, 0);
  return ways;
}

// Nothing when it is no line.
std::vector<PhLaserWay> middleOf(const std::vector<Outline> &part,
                                 bool isLetter) {
  float area = 0.0f, around = 0.0f;
  for (const Outline &outline : part) {
    area += areaOf(outline);
    around += lengthOf(outline, true);
  }
  area = std::abs(area);
  const float width = 2.0f * area / around;
  if (!(width > 0.0f) || !std::isfinite(width) ||
      around / width / kStep > kMostPoints ||
      around * around < (part.size() > 1 ? kHollow : kRound) * 4.0f *
                            std::numbers::pi_v<float> * area)
    return {};

  // In its own widths, about one of its points.
  const PhVector2f origin = part.front().front();
  std::vector<Outline> own;
  for (const Outline &outline : part) {
    Outline placed;
    for (const PhVector2f &p : outline)
      placed.push_back(PhVector2f((p - origin) * (1.0f / width)));
    own.push_back(std::move(placed));
  }
  Mesh mesh(PhOutlines::triangles(own, false));
  mesh.divide(kStep);
  Web web = webOf(mesh);
  prune(web);
  std::vector<std::pair<float, float>> widths; // and for how long it is so
  float widest = 0.0f, whole = 0.0f;
  for (const Web::Place &place : web.places) {
    if (place.gone)
      continue;
    float length = 0.0f;
    for (const uint32_t next : place.next)
      if (next != kNone)
        length += apart(place.at, web.places[next].at) * 0.5f;
    widths.emplace_back(place.radius * 2.0f, length);
    widest = std::max(widest, place.radius * 2.0f);
    whole += length;
  }
  std::ranges::sort(widths);
  float usual = 0.0f;
  for (float passed = 0.0f; const auto &[each, length] : widths) {
    usual = each;
    if ((passed += length) >= whole * 0.5f)
      break;
  }

  std::vector<Knot> knots;
  std::vector<Branch> branches;
  gather(web, knots, branches);
  straighten(knots, branches);
  lengthen(branches, own);
  float length = 0.0f;
  for (Branch &branch : branches) {
    length += lengthOf(branch.points, branch.closed);
    if (branch.closed)
      branch.points.push_back(branch.points.front());
    thin(branch.points, kOff);
    if (branch.closed)
      branch.points.pop_back();
  }
  if (!(length >= kLong * widest) ||
      (!isLetter && widest > (kEven + length / widest / kLonger) * usual))
    return {};
  auto ways = joined(std::move(branches), knots.size());
  for (PhLaserWay &way : ways)
    for (PhVector2f &p : way.points)
      p = PhVector2f(origin + p * width);
  return ways;
}

} // namespace

std::vector<PhLaserWay> phLaserMiddle(std::span<const Outline> outlines,
                                      bool areLetter) {
  std::vector<Outline> whole;
  for (const Outline &outline : outlines)
    if (outline.size() > 2)
      whole.push_back(outline);
  std::vector<PhLaserWay> ways;
  for (std::vector<Outline> &part : partsOf(whole)) {
    auto middle = middleOf(part, areLetter);
    if (middle.empty())
      for (Outline &outline : part)
        middle.push_back({std::move(outline), true});
    std::ranges::move(middle, std::back_inserter(ways));
  }
  return ways;
}
