#include "core/PhMeshExtrude.hpp"

#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>

#include <tesselator.h>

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

struct TessDelete {
  void operator()(TESStesselator *tess) const { tessDeleteTess(tess); }
};
using Tess = std::unique_ptr<TESStesselator, TessDelete>;

void addTo(TESStesselator *tess, const std::vector<Vec> &points) {
  std::vector<float> flat;
  flat.reserve(points.size() * 2);
  for (const Vec &p : points) {
    flat.push_back(static_cast<float>(p.x));
    flat.push_back(static_cast<float>(p.y));
  }
  // It copies them.
  tessAddContour(tess, 2, flat.data(), sizeof(float) * 2,
                 static_cast<int>(points.size()));
}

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
  const Tess tess(tessNewTess(nullptr));
  if (!tess)
    return rings;
  bool any = false;
  for (const Outline &outline : outlines) {
    std::vector<Vec> points;
    points.reserve(outline.size());
    for (const PhVector2f &p : outline)
      if (std::isfinite(p.x()) && std::isfinite(p.y()))
        points.push_back({p.x(), p.y()});
    if (points.size() < 3)
      continue;
    addTo(tess.get(), points);
    any = true;
  }
  // Told which way it faces, or it goes by the outlines' own.
  const TESSreal front[3] = {0, 0, 1};
  if (!any || !tessTesselate(tess.get(), TESS_WINDING_NONZERO,
                             TESS_BOUNDARY_CONTOURS, 0, 2, front))
    return rings;
  const TESSreal *points = tessGetVertices(tess.get());
  const TESSindex *ranges = tessGetElements(tess.get());
  for (int i = 0; i < tessGetElementCount(tess.get()); ++i) {
    std::vector<Vec> ring;
    for (int k = 0; k < ranges[i * 2 + 1]; ++k) {
      const TESSreal *p = points + (ranges[i * 2] + k) * 2;
      ring.push_back({p[0], p[1]});
    }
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
double roomAlong(const std::vector<Ring> &rings, const Ring &ring, size_t i,
                 Vec way, double enough) {
  double room = enough;
  const Vec p = ring.at[i];
  // Nothing further off than this comes near that circle.
  const double reach = (way.length() + 1.0) * enough;
  const double longer = way.dot(way) - 1.0;
  for (const Ring &other : rings) {
    const bool own = &other == &ring;
    for (size_t k = 0; k < other.size(); ++k) {
      const Vec from = other.at[k], to = other.at[other.next(k)];
      if (std::min(from.x, to.x) > p.x + reach ||
          std::max(from.x, to.x) < p.x - reach ||
          std::min(from.y, to.y) > p.y + reach ||
          std::max(from.y, to.y) < p.y - reach)
        continue;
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
        continue;
      const Vec inwards = other.inwards[k];
      const double away = inwards.dot(off);
      const double nearing = 1.0 - inwards.dot(way);
      if (away < 0.0 || nearing < 1e-9)
        continue;
      const double met = away / nearing;
      if (met >= room)
        continue;
      const Vec side = to - from;
      const double along = (off + way * met).dot(side);
      if (along >= 0.0 && along <= side.dot(side))
        room = met;
    }
  }
  return room;
}

double roomFor(const std::vector<Ring> &rings, const Ring &ring, size_t i,
               double enough) {
  const Vec a = ring.inwards[ring.before(i)], b = ring.inwards[i];
  double room = roomAlong(rings, ring, i, ring.way[i], enough);
  // In an inner corner its two sides have to find room as well: where the bar
  // of an H meets a stem, the corner itself goes past the one across.
  if (a.cross(b) < 0.0 && a.dot(b) < kStraightCos)
    room = std::min({room, roomAlong(rings, ring, i, a, enough),
                     roomAlong(rings, ring, i, b, enough)});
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
  for (Ring &ring : rings)
    for (size_t i = 0; i < ring.size(); ++i)
      ring.inset[i] = kMostInset * roomFor(rings, ring, i, bevel / kMostInset);

  // The points have room, and between two of them a long side may still run
  // into something: those go less far until it does not.
  constexpr int kTries = 12;
  for (int attempt = 0; attempt <= kTries; ++attempt) {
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
        for (size_t s = r; s < rings.size(); ++s) {
          const Ring &two = rings[s];
          for (size_t k = s == r ? i + 2 : 0; k < two.size(); ++k) {
            if (s == r && two.next(k) == i)
              continue;
            if (cross(a, b, two.moved(k), two.moved(two.next(k)))) {
              mark(r, i);
              mark(s, k);
            }
          }
        }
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

void addFaces(const std::vector<Ring> &rings, double half, Solid &solid) {
  const Tess tess(tessNewTess(nullptr));
  if (!tess)
    return;
  tessSetOption(tess.get(), TESS_CONSTRAINED_DELAUNAY_TRIANGULATION, 1);
  for (const Ring &ring : rings) {
    std::vector<Vec> drawn(ring.size());
    for (size_t i = 0; i < ring.size(); ++i)
      drawn[i] = ring.moved(i);
    addTo(tess.get(), drawn);
  }
  const TESSreal front[3] = {0, 0, 1};
  if (!tessTesselate(tess.get(), TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 2,
                     front))
    return;
  const auto first = static_cast<uint32_t>(solid.vertices.size());
  const auto count = static_cast<uint32_t>(tessGetVertexCount(tess.get()));
  const TESSreal *points = tessGetVertices(tess.get());
  for (const double side : {1.0, -1.0})
    for (uint32_t i = 0; i < count; ++i) {
      const double x = points[i * 2], y = points[i * 2 + 1];
      solid.vertices.push_back(vertexAt(x, y, side * half, {}, side, x, -y));
    }
  const TESSindex *triangles = tessGetElements(tess.get());
  for (int i = 0; i < tessGetElementCount(tess.get()); ++i) {
    const TESSindex *t = triangles + i * 3;
    if (t[0] == TESS_UNDEF || t[1] == TESS_UNDEF || t[2] == TESS_UNDEF)
      continue;
    const uint32_t a = first + static_cast<uint32_t>(t[0]);
    const uint32_t b = first + static_cast<uint32_t>(t[1]);
    const uint32_t c = first + static_cast<uint32_t>(t[2]);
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

Solid extrude(std::span<const Outline> outlines, const Settings &settings) {
  Solid solid;
  std::vector<Ring> rings = cleaned(outlines, settings.tolerance);
  if (rings.empty())
    return solid;
  const double half = std::max(settings.depth, 0.0f) * 0.5;
  const double bevel =
      std::min(static_cast<double>(std::max(settings.bevel, 0.0f)), half);
  if (bevel > 0.0)
    drawIn(rings, bevel);
  addFaces(rings, half, solid);
  if (half <= 0.0)
    return solid;
  const std::vector<Row> rows =
      rowsOf(half, bevel, std::clamp(settings.bevelSteps, 1, 32));
  for (const Ring &ring : rings)
    addSides(ring, rows, bevel, solid);
  return solid;
}

} // namespace PhMeshExtrude
