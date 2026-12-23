#include "core/PhMeshExtrude.hpp"

#include "core/PhByteArray.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <utility>

namespace PhMeshExtrude {

namespace {

// Neighbouring sides that turn less than this are drawn as one round one.
constexpr double kCreaseCos = 0.8660254; // 30 degrees
// A point is only left out where the line turns less than this.
constexpr double kStraightCos = 0.9659258; // 15 degrees
// How much of the way to the middle of a thin place the faces draw in: a ridge
// is left, so that they stay one piece.
constexpr double kMostInset = 0.9;

struct Vec {
  double x = 0.0, y = 0.0;
  Vec operator+(Vec o) const { return {x + o.x, y + o.y}; }
  Vec operator-(Vec o) const { return {x - o.x, y - o.y}; }
  Vec operator*(double s) const { return {x * s, y * s}; }
  double dot(Vec o) const { return x * o.x + y * o.y; }
  double cross(Vec o) const { return x * o.y - y * o.x; }
  double length() const { return std::hypot(x, y); }
};

// An outline with what it encloses on its left. What is said of an edge is
// under the index of the point it starts from.
struct Ring {
  std::vector<Vec> at;
  std::vector<Vec> inwards; // of each edge, of length 1
  std::vector<Vec> way;     // where each point goes for an inset of 1
  std::vector<double> inset;

  size_t size() const { return at.size(); }
  size_t next(size_t i) const { return i + 1 == at.size() ? 0 : i + 1; }
  size_t before(size_t i) const { return i == 0 ? at.size() - 1 : i - 1; }
  Vec moved(size_t i) const { return at[i] + way[i] * inset[i]; }
};

// The sides of rings by where they are, to look only at those near a place.
class Near {
public:
  struct Side {
    uint32_t ring, at;
  };
  // Of the rings as they are, or drawn in.
  Near(const std::vector<Ring> &rings, bool moved) {
    _least = {kFar, kFar};
    Vec most{-kFar, -kFar};
    size_t count = 0;
    const auto place = [&](const Ring &ring, size_t i) {
      return moved ? ring.moved(i) : ring.at[i];
    };
    for (const Ring &ring : rings) {
      count += ring.size();
      for (size_t i = 0; i < ring.size(); ++i) {
        const Vec p = place(ring, i);
        _least = {std::min(_least.x, p.x), std::min(_least.y, p.y)};
        most = {std::max(most.x, p.x), std::max(most.y, p.y)};
      }
    }
    _across = std::clamp(static_cast<int>(std::sqrt(count)), 1, 512);
    _scale = _across / std::max({most.x - _least.x, most.y - _least.y, 1e-9});
    _cells.resize(static_cast<size_t>(_across) * _across);
    for (uint32_t r = 0; r < rings.size(); ++r)
      for (uint32_t i = 0; i < rings[r].size(); ++i) {
        const Vec a = place(rings[r], i), b = place(rings[r], rings[r].next(i));
        each({std::min(a.x, b.x), std::min(a.y, b.y)},
             {std::max(a.x, b.x), std::max(a.y, b.y)},
             [&](std::vector<Side> &cell) { cell.push_back({r, i}); });
      }
  }
  // Those that may be in a box, some more than once.
  template <typename Visit> void in(Vec least, Vec most, Visit &&visit) {
    each(least, most, [&](std::vector<Side> &cell) {
      for (const Side &side : cell)
        visit(side);
    });
  }

private:
  static constexpr double kFar = 1e300;
  int cell(double at) const {
    return static_cast<int>(
        std::clamp(std::floor(at * _scale), 0.0, _across - 1.0));
  }
  template <typename Visit> void each(Vec least, Vec most, Visit &&visit) {
    for (int y = cell(least.y - _least.y); y <= cell(most.y - _least.y); ++y)
      for (int x = cell(least.x - _least.x); x <= cell(most.x - _least.x); ++x)
        visit(_cells[static_cast<size_t>(y) * _across + x]);
  }
  Vec _least;
  double _scale = 1.0;
  int _across = 1;
  std::vector<std::vector<Side>> _cells;
};

// Without the points that say nothing: ones on top of the one before, and ones
// that are as good as on the line between those kept.
std::vector<Vec> thinned(const std::vector<Vec> &points, double tolerance) {
  std::vector<Vec> distinct;
  for (const Vec &p : points)
    if (distinct.empty() || (p - distinct.back()).length() > 1e-7)
      distinct.push_back(p);
  while (distinct.size() > 1 &&
         (distinct.front() - distinct.back()).length() <= 1e-7)
    distinct.pop_back();
  if (tolerance <= 0.0 || distinct.size() < 4)
    return distinct;

  std::vector<Vec> kept{distinct.front()};
  size_t last = 0;
  for (size_t i = 1; i < distinct.size(); ++i) {
    const Vec from = distinct[last];
    const Vec to = distinct[(i + 1) % distinct.size()];
    const Vec along = to - from;
    const double length = along.length();
    bool needed = length < 1e-9;
    for (size_t k = last + 1; k <= i && !needed; ++k)
      needed = std::abs(along.cross(distinct[k] - from)) > tolerance * length;
    if (!needed) {
      const Vec first = distinct[last + 1] - from;
      const Vec end = to - distinct[i];
      needed = first.dot(end) < kStraightCos * first.length() * end.length();
    }
    if (needed) {
      kept.push_back(distinct[i]);
      last = i;
    }
  }
  return kept.size() < 3 ? distinct : kept;
}

// The outlines of what they enclose together: none crosses itself or another,
// and each has the inside on its left.
std::vector<Ring> cleaned(std::span<const Outline> outlines, double tolerance) {
  std::vector<Ring> rings;
  for (const Outline &outline : PhOutlines::enclosed(outlines)) {
    std::vector<Vec> ring;
    ring.reserve(outline.size());
    for (const PhVector2f &p : outline)
      ring.push_back({p.x(), p.y()});
    ring = thinned(ring, tolerance);
    double area = 0.0;
    for (size_t k = 0; k < ring.size(); ++k)
      area += ring[k].cross(ring[(k + 1) % ring.size()]);
    if (ring.size() >= 3 && std::abs(area) > 1e-12)
      rings.push_back({std::move(ring), {}, {}, {}});
  }
  for (Ring &ring : rings) {
    const size_t count = ring.size();
    ring.inset.assign(count, 0.0);
    for (size_t i = 0; i < count; ++i) {
      const Vec along = ring.at[ring.next(i)] - ring.at[i];
      const double length = along.length();
      ring.inwards.push_back({-along.y / length, along.x / length});
    }
    for (size_t i = 0; i < count; ++i) {
      // As far from the one side as from the other. At a point as sharp as a
      // needle that would be endlessly far.
      const Vec a = ring.inwards[ring.before(i)], b = ring.inwards[i];
      ring.way.push_back((a + b) * (1.0 / std::max(1.0 + a.dot(b), 0.05)));
    }
  }
  return rings;
}

// How far point `i` of `ring` can go along `way`: until a circle around where
// it is, touching the side it left, touches anything else. Ways that end there
// cross no other, whatever the shape. More than `enough` is not looked for.
double roomAlong(const std::vector<Ring> &rings, Near &sides, const Ring &ring,
                 size_t i, Vec way, double enough) {
  double room = enough;
  const Vec p = ring.at[i];
  // Nothing further off than this comes near that circle.
  const double reach = (way.length() + 1.0) * enough;
  const double longer = way.dot(way) - 1.0;
  sides.in({p.x - reach, p.y - reach}, {p.x + reach, p.y + reach},
           [&](const Near::Side &side) {
             const Ring &other = rings[side.ring];
             const bool own = &other == &ring;
             const size_t k = side.at;
             const Vec from = other.at[k], to = other.at[other.next(k)];
             if (std::min(from.x, to.x) > p.x + reach ||
                 std::max(from.x, to.x) < p.x - reach ||
                 std::min(from.y, to.y) > p.y + reach ||
                 std::max(from.y, to.y) < p.y - reach)
               return;
             // A point of it.
             const bool near =
                 own && (k == i || k == ring.before(i) || k == ring.next(i));
             const Vec off = p - from;
             if (!near) {
               const double b = 2.0 * way.dot(off), c = off.dot(off);
               const double under = b * b - 4.0 * longer * c;
               if (b < 0.0 && under >= 0.0)
                 room = std::min(room, 2.0 * c / (-b + std::sqrt(under)));
             }
             // The side from there on.
             if (own && (k == i || k == ring.before(i)))
               return;
             const Vec inwards = other.inwards[k];
             const double away = inwards.dot(off);
             const double nearing = 1.0 - inwards.dot(way);
             if (away < 0.0 || nearing < 1e-9)
               return;
             const double met = away / nearing;
             if (met >= room)
               return;
             const Vec run = to - from;
             const double along = (off + way * met).dot(run);
             if (along >= 0.0 && along <= run.dot(run))
               room = met;
           });
  return room;
}

double roomFor(const std::vector<Ring> &rings, Near &sides, const Ring &ring,
               size_t i, double enough) {
  const Vec a = ring.inwards[ring.before(i)], b = ring.inwards[i];
  double room = roomAlong(rings, sides, ring, i, ring.way[i], enough);
  // In an inner corner its two sides have to find room as well: where the bar
  // of an H meets a stem, the corner itself goes past the one across.
  if (a.cross(b) < 0.0 && a.dot(b) < kStraightCos)
    room = std::min({room, roomAlong(rings, sides, ring, i, a, enough),
                     roomAlong(rings, sides, ring, i, b, enough)});
  return room;
}

// Two lines that cross, or lie on one another.
bool cross(Vec a, Vec b, Vec c, Vec d) {
  if (std::max(a.x, b.x) < std::min(c.x, d.x) ||
      std::max(c.x, d.x) < std::min(a.x, b.x) ||
      std::max(a.y, b.y) < std::min(c.y, d.y) ||
      std::max(c.y, d.y) < std::min(a.y, b.y))
    return false;
  const double c1 = (b - a).cross(c - a), d1 = (b - a).cross(d - a);
  const double a1 = (d - c).cross(a - c), b1 = (d - c).cross(b - c);
  const double least = 1e-9 * ((b - a).length() + (d - c).length());
  if (std::max({std::abs(a1), std::abs(b1), std::abs(c1), std::abs(d1)}) <
      least)
    return true;
  return (c1 > 0.0) != (d1 > 0.0) && (a1 > 0.0) != (b1 > 0.0);
}

// How far each point goes in: `bevel`, or as far as there is room.
void drawIn(std::vector<Ring> &rings, double bevel) {
  Near sides(rings, false);
  for (Ring &ring : rings)
    for (size_t i = 0; i < ring.size(); ++i)
      ring.inset[i] =
          kMostInset * roomFor(rings, sides, ring, i, bevel / kMostInset);

  // The points have room, and between two of them a long side may still run
  // into something: those go less far until it does not.
  constexpr int kTries = 12;
  for (int attempt = 0; attempt <= kTries; ++attempt) {
    Near drawn(rings, true);
    std::vector<std::vector<bool>> less(rings.size());
    for (size_t r = 0; r < rings.size(); ++r)
      less[r].assign(rings[r].size(), false);
    bool any = false;
    const auto mark = [&](size_t r, size_t i) {
      less[r][i] = less[r][rings[r].next(i)] = any = true;
    };
    for (size_t r = 0; r < rings.size(); ++r) {
      const Ring &one = rings[r];
      for (size_t i = 0; i < one.size(); ++i) {
        const Vec a = one.moved(i), b = one.moved(one.next(i));
        if ((b - a).dot(one.at[one.next(i)] - one.at[i]) <= 0.0)
          mark(r, i);
        drawn.in({std::min(a.x, b.x), std::min(a.y, b.y)},
                 {std::max(a.x, b.x), std::max(a.y, b.y)},
                 [&](const Near::Side &side) {
                   const auto [s, k] = side;
                   const Ring &two = rings[s];
                   // Each pair once, and none that have a point in common.
                   if (s < r || (s == r && (k < i + 2 || two.next(k) == i)))
                     return;
                   if (cross(a, b, two.moved(k), two.moved(two.next(k)))) {
                     mark(r, i);
                     mark(s, k);
                   }
                 });
      }
    }
    if (!any)
      return;
    for (size_t r = 0; r < rings.size(); ++r)
      for (size_t i = 0; i < rings[r].size(); ++i)
        if (less[r][i])
          rings[r].inset[i] *= attempt + 1 < kTries ? 0.7 : 0.0;
  }
}

PhMesh3d::Vertex vertexAt(double x, double y, double z, Vec outwards,
                          double back, double u, double v) {
  PhMesh3d::Vertex vertex;
  vertex.position = {static_cast<float>(x), static_cast<float>(y),
                     static_cast<float>(z)};
  vertex.normal = {static_cast<float>(outwards.x),
                   static_cast<float>(outwards.y), static_cast<float>(back)};
  vertex.color = {1.0f, 1.0f, 1.0f, 1.0f};
  vertex.texCoord = {static_cast<float>(u), static_cast<float>(v)};
  return vertex;
}

// Puts the points of the faces that are on one of their edges into the ring
// there: were they not points of the sides too, there would be cracks.
void split(std::vector<Ring> &rings, const std::vector<PhVector2f> &points,
           double scale) {
  struct Place {
    size_t at;
    double share;
    Vec point;
  };
  std::vector<std::vector<Place>> places(rings.size());
  Near sides(rings, true);
  for (const PhVector2f &point : points) {
    const Vec p{point.x(), point.y()};
    double nearest = scale * 1e-4;
    Near::Side best{};
    double share = 0.0;
    sides.in(
        {p.x - nearest, p.y - nearest}, {p.x + nearest, p.y + nearest},
        [&](const Near::Side &side) {
          const Ring &ring = rings[side.ring];
          const Vec a = ring.moved(side.at);
          const Vec along = ring.moved(ring.next(side.at)) - a;
          const double length = along.dot(along);
          const double t =
              length > 0.0 ? std::clamp((p - a).dot(along) / length, 0.0, 1.0)
                           : 0.0;
          if (const double off = (p - a - along * t).length(); off < nearest) {
            nearest = off;
            best = side;
            share = t;
          }
        });
    if (share > 0.0 && share < 1.0)
      places[best.ring].push_back({best.at, share, p});
  }
  for (size_t r = 0; r < rings.size(); ++r) {
    if (places[r].empty())
      continue;
    std::ranges::sort(places[r], [](const Place &a, const Place &b) {
      return std::pair(a.at, a.share) < std::pair(b.at, b.share);
    });
    const Ring whole = std::move(rings[r]);
    Ring &ring = rings[r] = {};
    auto place = places[r].begin();
    for (size_t i = 0; i < whole.size(); ++i) {
      const auto put = [&](Vec at, Vec way, double inset) {
        ring.at.push_back(at);
        ring.way.push_back(way);
        ring.inset.push_back(inset);
        ring.inwards.push_back(whole.inwards[i]);
      };
      put(whole.at[i], whole.way[i], whole.inset[i]);
      const size_t to = whole.next(i);
      for (; place != places[r].end() && place->at == i; ++place) {
        const Vec edge =
            whole.at[i] + (whole.at[to] - whole.at[i]) * place->share;
        const double inset =
            whole.inset[i] + (whole.inset[to] - whole.inset[i]) * place->share;
        // Where it is on the face to the last digit, bevel or none.
        put(inset > 0.0 ? edge : place->point,
            inset > 0.0 ? (place->point - edge) * (1.0 / inset) : Vec{}, inset);
      }
    }
  }
}

void addFaces(std::vector<Ring> &rings, double half,
              std::span<const Outline> cuts, Solid &solid) {
  std::vector<Outline> outlines;
  std::map<std::pair<float, float>, bool> known;
  for (const Ring &ring : rings) {
    Outline &outline = outlines.emplace_back();
    for (size_t i = 0; i < ring.size(); ++i) {
      const Vec p = ring.moved(i);
      outline.push_back({static_cast<float>(p.x), static_cast<float>(p.y)});
      known[{outline.back().x(), outline.back().y()}] = true;
    }
  }
  PhOutlines::Triangles made;
  if (cuts.empty()) {
    made = PhOutlines::triangles(outlines, true);
  } else {
    const PhOutlines::Inside inside(outlines);
    outlines.insert(outlines.end(), cuts.begin(), cuts.end());
    made = PhOutlines::triangles(outlines, false);
    std::vector<uint32_t> kept;
    std::map<std::pair<uint32_t, uint32_t>, int> edges;
    for (size_t i = 0; i < made.indices.size(); i += 3) {
      const uint32_t *t = &made.indices[i];
      if (!inside.contains(PhVector2f(
              (made.points[t[0]] + made.points[t[1]] + made.points[t[2]]) *
              (1.0f / 3.0f))))
        continue;
      kept.insert(kept.end(), t, t + 3);
      for (int k = 0; k < 3; ++k)
        ++edges[std::minmax(t[k], t[(k + 1) % 3])];
    }
    made.indices = std::move(kept);
    std::vector<PhVector2f> added;
    for (const auto &[edge, count] : edges)
      if (count == 1)
        for (const uint32_t end : {edge.first, edge.second}) {
          const PhVector2f &p = made.points[end];
          if (known.try_emplace({p.x(), p.y()}, true).second)
            added.push_back(p);
        }
    if (!added.empty()) {
      const PhVector2f across(inside.most() - inside.least());
      split(rings, added, std::max(across.x(), across.y()));
    }
  }

  const auto first = static_cast<uint32_t>(solid.vertices.size());
  const auto count = static_cast<uint32_t>(made.points.size());
  for (const double side : {1.0, -1.0})
    for (const PhVector2f &p : made.points)
      solid.vertices.push_back(
          vertexAt(p.x(), p.y(), side * half, {}, side, p.x(), -p.y()));
  for (size_t i = 0; i < made.indices.size(); i += 3) {
    const uint32_t a = first + made.indices[i];
    const uint32_t b = first + made.indices[i + 1];
    const uint32_t c = first + made.indices[i + 2];
    solid.faces.insert(solid.faces.end(),
                       {a, b, c, a + count, c + count, b + count});
  }
}

// A line around the solid, from the front face (-Z) to the back one.
struct Row {
  double z = 0.0;
  double inset = 0.0;           // of what the point goes in, 0 to 1
  double out = 1.0, back = 0.0; // where it faces, were the bevel round
  double v = 0.0;
  bool joined = false; // to the one before; else an edge is between them
};

std::vector<Row> rowsOf(double half, double bevel, int steps) {
  std::vector<Row> rows;
  const double wall = half - bevel;
  if (bevel <= 0.0) {
    rows = {{-half, 0.0, 1.0, 0.0}, {half, 0.0, 1.0, 0.0, 0.0, true}};
  } else if (steps <= 1) {
    const double slope = std::numbers::sqrt2 / 2.0;
    rows = {{-half, 1.0, slope, -slope},
            {-wall, 0.0, slope, -slope, 0.0, true}};
    if (wall > 0.0) {
      rows.push_back({-wall, 0.0, 1.0, 0.0});
      rows.push_back({wall, 0.0, 1.0, 0.0, 0.0, true});
    }
    rows.push_back({wall, 0.0, slope, slope});
    rows.push_back({half, 1.0, slope, slope, 0.0, true});
  } else {
    const auto turned = [&](int step, double side) {
      const double angle = std::numbers::pi / 2.0 * step / steps;
      const double c = step == steps ? 0.0 : std::cos(angle);
      const double s = step == steps ? 1.0 : std::sin(angle);
      return Row{side * (wall + bevel * s), 1.0 - c, c, side * s, 0.0, true};
    };
    for (int step = steps; step >= 0; --step)
      rows.push_back(turned(step, -1.0));
    rows.front().joined = false;
    for (int step = wall > 0.0 ? 0 : 1; step <= steps; ++step)
      rows.push_back(turned(step, 1.0));
  }
  for (size_t i = 1; i < rows.size(); ++i)
    rows[i].v =
        rows[i - 1].v + std::hypot(rows[i].z - rows[i - 1].z,
                                   (rows[i].inset - rows[i - 1].inset) * bevel);
  return rows;
}

void addSides(const Ring &ring, const std::vector<Row> &rows, double bevel,
              Solid &solid) {
  // One column of vertices at a point, facing the way `outwards` says.
  const auto column = [&](size_t i, Vec outwards, double u) {
    const auto first = static_cast<uint32_t>(solid.vertices.size());
    for (const Row &row : rows) {
      const Vec at = ring.at[i] + ring.way[i] * (ring.inset[i] * row.inset);
      // Where less went off, the bevel is steeper.
      double out = 1.0, back = 0.0;
      if (row.back != 0.0 && ring.inset[i] > 0.0) {
        out = row.out * bevel;
        back = row.back * ring.inset[i];
        const double length = std::hypot(out, back);
        out /= length;
        back /= length;
      }
      solid.vertices.push_back(
          vertexAt(at.x, at.y, row.z, outwards * out, back, u, row.v));
    }
    return first;
  };
  const auto round = [&](size_t i) {
    return ring.inwards[ring.before(i)].dot(ring.inwards[i]) > kCreaseCos;
  };
  const auto facing = [&](size_t i, size_t edge) {
    Vec inwards = ring.inwards[edge];
    if (round(i)) {
      inwards = ring.inwards[ring.before(i)] + ring.inwards[i];
      inwards = inwards * (1.0 / inwards.length());
    }
    return inwards * -1.0;
  };

  double u = 0.0;
  uint32_t left = column(0, facing(0, 0), u);
  for (size_t i = 0; i < ring.size(); ++i) {
    const size_t to = ring.next(i);
    u += (ring.at[to] - ring.at[i]).length();
    const uint32_t right = column(to, facing(to, i), u);
    for (uint32_t row = 1; row < rows.size(); ++row)
      if (rows[row].joined) {
        const uint32_t a = left + row - 1, b = right + row - 1;
        solid.sides.insert(solid.sides.end(), {a, b, b + 1, a, b + 1, a + 1});
      }
    // At a corner the next side has its own.
    left = to == 0 || round(to) ? right : column(to, facing(to, to), u);
  }
}

} // namespace

Solid extrude(std::span<const Outline> outlines, const Settings &settings,
              std::span<const Outline> cuts) {
  Solid solid;
  std::vector<Ring> rings = cleaned(outlines, settings.tolerance);
  if (rings.empty())
    return solid;
  const double half = std::max(settings.depth, 0.0f) * 0.5;
  const double bevel =
      std::min(static_cast<double>(std::max(settings.bevel, 0.0f)), half);
  if (bevel > 0.0)
    drawIn(rings, bevel);
  addFaces(rings, half, cuts, solid);
  if (half <= 0.0)
    return solid;
  const std::vector<Row> rows =
      rowsOf(half, bevel, std::clamp(settings.bevelSteps, 1, 32));
  for (const Ring &ring : rings)
    addSides(ring, rows, bevel, solid);
  return solid;
}

std::shared_ptr<PhMesh3d> meshOf(const Solid &solid, uint32_t sidesSlot) {
  std::vector<uint32_t> indices = solid.faces;
  indices.insert(indices.end(), solid.sides.begin(), solid.sides.end());
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(solid.vertices.data()),
                  solid.vertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(solid.vertices.size()));
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  const auto faces = static_cast<uint32_t>(solid.faces.size());
  const auto sides = static_cast<uint32_t>(solid.sides.size());
  if (sidesSlot != 0 && sides > 0) {
    mesh->addSubMesh({0, faces, 0, 0});
    mesh->addSubMesh({faces, sides, 0, sidesSlot});
  } else {
    mesh->addSubMesh({0, faces + sides, 0, 0});
  }
  return mesh;
}

} // namespace PhMeshExtrude
