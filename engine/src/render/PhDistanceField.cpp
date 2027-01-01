#include "render/PhDistanceField.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhShowClock.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <span>
#include <thread>
#include <unordered_map>
#include <utility>

#include <Eigen/Dense>

namespace {

using V = Eigen::Vector3f;
using D = Eigen::Vector3d;
using Triangle = std::array<uint32_t, 3>;

struct Surface {
  std::vector<V> points;
  std::vector<Triangle> triangles;
};

// Cells in the box round the mesh, and along its longest side at most.
constexpr float kCells = 64.0f * 64.0f * 64.0f;
constexpr float kLongest = 120.0f;
// Round it on every side: what is outside of the grid is outside of the mesh.
constexpr int kMargin = 2;
constexpr unsigned kThreads = 4;
// Of the area, the square of what is open of the edges before it is no solid.
constexpr double kOpen = 0.05;
// Of a cell, half of how thick a wall is made that is thinner: what lies
// between the corners is seen however they lie about it, on the slant too.
constexpr float kHalfWall = 0.6f;
// Places of a grid that are looked at for whether they are inside.
constexpr double kMostTried = 1 << 24;

Surface surfaceOf(const PhMesh3d &mesh) {
  Surface surface;
  if (mesh.topology() != PhMesh3d::Topology::Triangles)
    return surface;
  const auto vertices = mesh.vertices();
  surface.points.reserve(vertices.size());
  for (const auto &vertex : vertices)
    surface.points.push_back(vertex.position.toEigen());
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  const uint32_t count =
      mesh.indexCount() ? mesh.indexCount() : mesh.vertexCount();
  const auto add = [&](uint32_t first, uint32_t corners, int64_t offset) {
    for (uint32_t i = first; i + 2 < first + corners && i + 2 < count; i += 3) {
      Triangle triangle;
      bool isThere = true;
      for (uint32_t k = 0; k < 3; ++k) {
        const int64_t at =
            (mesh.indexCount() ? int64_t(indices[i + k]) : int64_t(i + k)) +
            offset;
        isThere &= at >= 0 && at < int64_t(surface.points.size()) &&
                   surface.points[size_t(at)].allFinite();
        triangle[k] = uint32_t(at);
      }
      if (!isThere)
        continue;
      const V &a = surface.points[triangle[0]];
      const V across = (surface.points[triangle[1]] - a)
                           .cross(surface.points[triangle[2]] - a);
      if (across.squaredNorm() > 0.0f)
        surface.triangles.push_back(triangle);
    }
  };
  if (mesh.subMeshes().empty() || !mesh.indexCount())
    add(0, count, 0);
  else
    for (const auto &part : mesh.subMeshes())
      add(part.firstIndex, part.indexCount, part.vertexOffset);
  return surface;
}

// ── The convex shape round it ───────────────────────────────────────────────

// Of the points furthest out in so many directions: a box's corners are all
// among them, and of something round there are plenty.
constexpr int kDirections = 512;

// Empty for one that is flat.
Surface hullOf(const Surface &surface) {
  std::vector<uint32_t> used;
  for (const Triangle &triangle : surface.triangles)
    used.insert(used.end(), triangle.begin(), triangle.end());
  std::ranges::sort(used);
  used.erase(std::ranges::unique(used).begin(), used.end());
  if (used.empty())
    return {};

  std::vector<uint32_t> chosen;
  for (int i = 0; i < kDirections; ++i) {
    const float z = 1.0f - 2.0f * (float(i) + 0.5f) / float(kDirections);
    const float r = std::sqrt(std::max(1.0f - z * z, 0.0f));
    const float turn =
        float(i) * std::numbers::pi_v<float> * (3.0f - std::sqrt(5.0f));
    const V way(r * std::cos(turn), r * std::sin(turn), z);
    chosen.push_back(*std::ranges::max_element(
        used, {}, [&](uint32_t at) { return surface.points[at].dot(way); }));
  }
  std::ranges::sort(chosen);
  chosen.erase(std::ranges::unique(chosen).begin(), chosen.end());
  std::vector<D> points;
  for (const uint32_t at : chosen)
    points.push_back(surface.points[at].cast<double>());

  // Four of them that are not in one plane.
  const auto furthest = [&](auto &&away) {
    size_t best = 0;
    for (size_t i = 1; i < points.size(); ++i)
      if (away(points[i]) > away(points[best]))
        best = i;
    return best;
  };
  const size_t a = 0;
  const size_t b = furthest([&](const D &p) { return (p - points[a]).norm(); });
  const D line = points[b] - points[a];
  const double size = line.norm();
  const double nothing = size * 1e-5;
  if (!(size > 0.0))
    return {};
  const size_t c = furthest(
      [&](const D &p) { return line.cross(p - points[a]).norm() / size; });
  D up = line.cross(points[c] - points[a]);
  if (up.norm() / size <= nothing)
    return {};
  up.normalize();
  const size_t d =
      furthest([&](const D &p) { return std::abs(up.dot(p - points[a])); });
  if (std::abs(up.dot(points[d] - points[a])) <= nothing)
    return {};

  struct Face {
    Triangle at;
    D normal;
    double along;
  };
  std::vector<Face> faces;
  const D middle = (points[a] + points[b] + points[c] + points[d]) / 4.0;
  const auto add = [&](size_t i, size_t j, size_t k) {
    D normal = (points[j] - points[i]).cross(points[k] - points[i]);
    if (!(normal.norm() > 0.0))
      return;
    normal.normalize();
    if (normal.dot(middle - points[i]) > 0.0) {
      std::swap(j, k);
      normal = -normal;
    }
    faces.push_back({{uint32_t(i), uint32_t(j), uint32_t(k)},
                     normal,
                     normal.dot(points[i])});
  };
  add(a, b, c);
  add(a, b, d);
  add(a, c, d);
  add(b, c, d);
  for (size_t i = 0; i < points.size(); ++i) {
    // The faces it sees make way for ones from their rim to it.
    std::map<std::pair<uint32_t, uint32_t>, int> rim;
    std::vector<Face> kept;
    for (const Face &face : faces) {
      if (face.normal.dot(points[i]) - face.along <= nothing) {
        kept.push_back(face);
        continue;
      }
      for (int k = 0; k < 3; ++k) {
        const uint32_t from = face.at[size_t(k)];
        const uint32_t to = face.at[size_t((k + 1) % 3)];
        ++rim[std::minmax(from, to)];
      }
    }
    if (rim.empty())
      continue;
    faces = std::move(kept);
    for (const auto &[edge, count] : rim)
      if (count == 1)
        add(edge.first, edge.second, i);
  }

  Surface hull;
  for (const D &point : points)
    hull.points.push_back(point.cast<float>());
  for (const Face &face : faces)
    hull.triangles.push_back(face.at);
  return hull;
}

// ── Whether it is solid ─────────────────────────────────────────────────────

bool isClosed(const Surface &surface, float size) {
  // Corners in one place are one.
  struct Hash {
    size_t operator()(const std::array<int64_t, 3> &at) const {
      return size_t(at[0] * 73856093 ^ at[1] * 19349663 ^ at[2] * 83492791);
    }
  };
  std::unordered_map<std::array<int64_t, 3>, uint32_t, Hash> places;
  std::vector<uint32_t> placeOf(surface.points.size());
  const double grain = std::max(double(size) * 1e-5, 1e-12);
  for (size_t i = 0; i < surface.points.size(); ++i) {
    if (!surface.points[i].allFinite())
      continue;
    const D at = surface.points[i].cast<double>() / grain;
    placeOf[i] = places
                     .try_emplace({std::llround(at.x()), std::llround(at.y()),
                                   std::llround(at.z())},
                                  uint32_t(i))
                     .first->second;
  }
  // Each edge is gone along once either way.
  std::unordered_map<uint64_t, int> edges;
  double area = 0.0;
  for (const Triangle &triangle : surface.triangles) {
    const V &a = surface.points[triangle[0]];
    area += 0.5 * double((surface.points[triangle[1]] - a)
                             .cross(surface.points[triangle[2]] - a)
                             .norm());
    for (int k = 0; k < 3; ++k) {
      const uint64_t from = placeOf[triangle[size_t(k)]];
      const uint64_t to = placeOf[triangle[size_t((k + 1) % 3)]];
      if (from != to)
        edges[from < to ? from << 32 | to : to << 32 | from] +=
            from < to ? 1 : -1;
    }
  }
  double open = 0.0;
  for (const auto &[edge, count] : edges)
    if (count != 0)
      open += double((surface.points[size_t(edge >> 32)] -
                      surface.points[size_t(edge & 0xffffffffu)])
                         .norm());
  return open * open < kOpen * area;
}

// ── How far it is ───────────────────────────────────────────────────────────

// Ericson, Real-Time Collision Detection, 5.1.5.
V nearestOn(const V &p, const V &a, const V &b, const V &c) {
  const V ab = b - a, ac = c - a, ap = p - a;
  const float d1 = ab.dot(ap), d2 = ac.dot(ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
    return a;
  const V bp = p - b;
  const float d3 = ab.dot(bp), d4 = ac.dot(bp);
  if (d3 >= 0.0f && d4 <= d3)
    return b;
  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    return a + ab * (d1 / (d1 - d3));
  const V cp = p - c;
  const float d5 = ab.dot(cp), d6 = ac.dot(cp);
  if (d6 >= 0.0f && d5 <= d6)
    return c;
  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    return a + ac * (d2 / (d2 - d6));
  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f)
    return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
  const float whole = va + vb + vc;
  return whole > 0.0f ? V(a + ab * (vb / whole) + ac * (vc / whole)) : a;
}

// How far each corner is from the surface: worked out for those near a
// triangle, from where the nearest place is handed on from corner to corner.
// Further out that may be of the next best triangle, which is no matter there.
class Nearest {
public:
  Nearest(const Surface &surface, const PhDistanceField &field)
      : _surface(surface), _field(field), _origin(field.origin.toEigen()),
        _found(field.values.size()) {}

  // Round the triangles, for corners in the layers from `first` to `end`.
  void begin(uint32_t first, uint32_t end, const std::atomic<bool> *stop) {
    for (uint32_t i = 0; i < _surface.triangles.size(); ++i) {
      if (i % 1024 == 0 && stop && *stop)
        return;
      const auto &[a, b, c] = cornersOf(i);
      const V low = (a.cwiseMin(b).cwiseMin(c) - _origin) / _field.cell;
      const V high = (a.cwiseMax(b).cwiseMax(c) - _origin) / _field.cell;
      std::array<uint32_t, 3> from, to;
      for (size_t k = 0; k < 3; ++k) {
        from[k] = uint32_t(std::max(std::floor(low[int(k)]) - 1.0f, 0.0f));
        to[k] = std::min(uint32_t(std::ceil(high[int(k)]) + 1.0f),
                         _field.corners[k] - 1);
      }
      from[2] = std::max(from[2], first);
      to[2] = std::min(to[2], end - 1);
      const V normal = (b - a).cross(c - a).normalized();
      for (uint32_t z = from[2]; z <= to[2] && from[2] < end; ++z)
        for (uint32_t y = from[1]; y <= to[1]; ++y)
          for (uint32_t x = from[0]; x <= to[0]; ++x)
            // Of a large one on the slant, not all the corners in its box.
            if (std::abs(normal.dot(placeOf(x, y, z) - a)) <
                2.0f * _field.cell) {
              const V p = placeOf(x, y, z);
              offer(indexOf(x, y, z), p, placeOn(i, p), i);
            }
    }
  }

  // To and fro through all of them, then into the field's values.
  void spread(std::vector<float> &values, const std::atomic<bool> *stop) {
    for (int round = 0; round < 4 && !(stop && *stop); ++round)
      pass(round % 2 ? -1 : 1);
    size_t i = 0;
    for (uint32_t z = 0; z < _field.corners[2]; ++z)
      for (uint32_t y = 0; y < _field.corners[1]; ++y)
        for (uint32_t x = 0; x < _field.corners[0]; ++x, ++i)
          if (_found[i].triangle != kNone) {
            const V p = placeOf(x, y, z);
            values[i] = (p - placeOn(_found[i].triangle, p)).norm();
          }
  }

private:
  static constexpr uint32_t kNone = 0xffffffffu;
  struct Found {
    // So far away until there is one that no other is further.
    V place = V::Constant(1e18f);
    float away = std::numeric_limits<float>::max(); // its square
    uint32_t triangle = kNone;
  };

  std::array<V, 3> cornersOf(uint32_t triangle) const {
    const Triangle &t = _surface.triangles[triangle];
    return {_surface.points[t[0]], _surface.points[t[1]],
            _surface.points[t[2]]};
  }
  V placeOf(uint32_t x, uint32_t y, uint32_t z) const {
    return _origin + _field.cell * V(float(x), float(y), float(z));
  }
  size_t indexOf(uint32_t x, uint32_t y, uint32_t z) const {
    return x + _field.corners[0] * (y + size_t{_field.corners[1]} * z);
  }

  V placeOn(uint32_t triangle, const V &p) const {
    const Triangle &t = _surface.triangles[triangle];
    return nearestOn(p, _surface.points[t[0]], _surface.points[t[1]],
                     _surface.points[t[2]]);
  }
  void offer(size_t at, const V &p, const V &place, uint32_t triangle) {
    const float away = (p - place).squaredNorm();
    if (away < _found[at].away)
      _found[at] = {place, away, triangle};
  }

  // Each takes what those before it on the way have, when that is nearer.
  void pass(int way) {
    const int nx = int(_field.corners[0]), ny = int(_field.corners[1]),
              nz = int(_field.corners[2]);
    struct Beside {
      int x, y, z;
      ptrdiff_t at;
    };
    std::array<Beside, 13> besides;
    for (int i = 0; i < 13; ++i) {
      const int x = way * (i % 3 - 1), y = way * (i / 3 % 3 - 1),
                z = way * (i / 9 - 1);
      besides[size_t(i)] = {x, y, z,
                            x + ptrdiff_t(nx) * (y + ptrdiff_t(ny) * z)};
    }
    const auto isIn = [](int i, int count) { return i >= 0 && i < count; };
    const float sure = _field.cell * _field.cell;
    ptrdiff_t here = way > 0 ? 0 : ptrdiff_t(_found.size()) - 1;
    for (int k = 0; k < nz; ++k)
      for (int j = 0; j < ny; ++j)
        for (int i = 0; i < nx; ++i, here += way) {
          Found &mine = _found[size_t(here)];
          // So near, all the triangles that could be nearer were asked.
          if (mine.away <= sure)
            continue;
          const int x = way > 0 ? i : nx - 1 - i;
          const int y = way > 0 ? j : ny - 1 - j;
          const int z = way > 0 ? k : nz - 1 - k;
          const V p = placeOf(uint32_t(x), uint32_t(y), uint32_t(z));
          const bool isAtSide = x == 0 || y == 0 || z == 0 || x == nx - 1 ||
                                y == ny - 1 || z == nz - 1;
          const Found *best = nullptr;
          float away = mine.away;
          for (const Beside &beside : besides) {
            if (isAtSide &&
                (!isIn(x + beside.x, nx) || !isIn(y + beside.y, ny) ||
                 !isIn(z + beside.z, nz)))
              continue;
            const Found &found = _found[size_t(here + beside.at)];
            const float there = (p - found.place).squaredNorm();
            if (there < away) {
              away = there;
              best = &found;
            }
          }
          if (best)
            mine = {best->place, away, best->triangle};
        }
  }

  const Surface &_surface;
  const PhDistanceField &_field;
  const V _origin;
  std::vector<Found> _found;
};

// ── Inside and out ──────────────────────────────────────────────────────────

struct Crossing {
  uint32_t row;
  float at; // in cells from the first corner
  int turn; // which way through the surface
  V normal; // of the triangle there
};

// Where the grid's rows along `axis` go through the surface, in their order.
std::vector<Crossing> crossingsAlong(int axis, const Surface &surface,
                                     const PhDistanceField &field) {
  const int u = (axis + 1) % 3, v = (axis + 2) % 3;
  const int across = int(field.corners[size_t(u)]);
  const int down = int(field.corners[size_t(v)]);
  // A little beside the rows: straight through an edge would be through both
  // of its triangles, or neither.
  constexpr double kBesideU = 1.234e-4, kBesideV = 2.718e-4;
  const D origin = field.origin.toEigen().cast<double>();
  std::vector<Crossing> found;
  for (const Triangle &triangle : surface.triangles) {
    std::array<D, 3> p;
    for (size_t k = 0; k < 3; ++k) {
      p[k] = (surface.points[triangle[k]].cast<double>() - origin) /
             double(field.cell);
      p[k][u] -= kBesideU;
      p[k][v] -= kBesideV;
    }
    const double area = (p[1][u] - p[0][u]) * (p[2][v] - p[0][v]) -
                        (p[1][v] - p[0][v]) * (p[2][u] - p[0][u]);
    if (area == 0.0)
      continue;
    const V normal =
        D((p[1] - p[0]).cross(p[2] - p[0])).normalized().cast<float>();
    const auto [lowU, highU] = std::minmax({p[0][u], p[1][u], p[2][u]});
    const auto [lowV, highV] = std::minmax({p[0][v], p[1][v], p[2][v]});
    const int lastU = std::min(int(std::floor(highU)), across - 1);
    const int lastV = std::min(int(std::floor(highV)), down - 1);
    for (int j = std::max(int(std::ceil(lowV)), 0); j <= lastV; ++j)
      for (int i = std::max(int(std::ceil(lowU)), 0); i <= lastU; ++i) {
        std::array<double, 3> part;
        bool isIn = true;
        for (size_t k = 0; k < 3 && isIn; ++k) {
          const D &a = p[(k + 1) % 3], &b = p[(k + 2) % 3];
          part[k] =
              ((b[u] - a[u]) * (j - a[v]) - (b[v] - a[v]) * (i - a[u])) / area;
          isIn = part[k] >= 0.0;
        }
        if (isIn)
          found.push_back({uint32_t(j * across + i),
                           float(part[0] * p[0][axis] + part[1] * p[1][axis] +
                                 part[2] * p[2][axis]),
                           area > 0.0 ? 1 : -1, normal});
      }
  }
  std::ranges::sort(found, {}, [](const Crossing &crossing) {
    return std::pair(crossing.row, crossing.at);
  });
  return found;
}

// Calls `each` with every row that goes through the surface: where its first
// corner is among the values, how far it is to the next, how many there are,
// and what it goes through.
template <typename Each>
void forRows(int axis, const std::vector<Crossing> &crossings,
             const PhDistanceField &field, Each &&each) {
  const std::array<size_t, 3> step = {
      1, field.corners[0], size_t{field.corners[0]} * field.corners[1]};
  const size_t u = size_t(axis + 1) % 3, v = size_t(axis + 2) % 3;
  for (size_t first = 0; first < crossings.size();) {
    size_t end = first;
    while (end < crossings.size() && crossings[end].row == crossings[first].row)
      ++end;
    const size_t i = crossings[first].row % field.corners[u];
    const size_t j = crossings[first].row / field.corners[u];
    each(i * step[u] + j * step[v], step[size_t(axis)],
         field.corners[size_t(axis)],
         std::span(crossings).subspan(first, end - first));
    first = end;
  }
}

} // namespace

PhVector3f PhDistanceField::reach() const {
  const V low = origin.toEigen();
  const V high =
      low + cell * V(float(corners[0]) - 1.0f, float(corners[1]) - 1.0f,
                     float(corners[2]) - 1.0f);
  return PhVector3f(V(low.cwiseAbs().cwiseMax(high.cwiseAbs())));
}

float PhDistanceField::at(const PhVector3f &place) const {
  std::array<uint32_t, 3> corner{};
  std::array<float, 3> share{};
  for (int axis = 0; axis < 3; ++axis) {
    const float along = std::clamp((place[axis] - origin[axis]) / cell, 0.0f,
                                   static_cast<float>(corners[axis] - 1));
    corner[axis] = std::min(static_cast<uint32_t>(along), corners[axis] - 2);
    share[axis] = along - static_cast<float>(corner[axis]);
  }
  double sum = 0.0;
  for (uint32_t i = 0; i < 8; ++i) {
    double much = 1.0;
    size_t index = 0, step = 1;
    for (int axis = 0; axis < 3; ++axis) {
      const uint32_t side = (i >> axis) & 1u;
      much *= side ? share[axis] : 1.0f - share[axis];
      index += (corner[axis] + side) * step;
      step *= corners[axis];
    }
    if (much > 0.0)
      sum += much * double(values[index]);
  }
  return static_cast<float>(sum);
}

PhDistanceField::Inside PhDistanceField::fill(const PhVector3f &apart,
                                              const PhAABB &about,
                                              size_t most) const {
  Inside inside;
  if (values.empty() || !about.isValid() || most == 0)
    return inside;
  const D low = origin.toEigen().cast<double>();
  const D size =
      double(cell) * D(double(corners[0]) - 1.0, double(corners[1]) - 1.0,
                       double(corners[2]) - 1.0);
  const double longest = size.maxCoeff();
  D step;
  for (int axis = 0; axis < 3; ++axis) {
    const double asked = std::abs(double(apart[axis]));
    step[axis] = asked >= longest * 1e-4 ? std::min(asked, longest * 4.0)
                                         : longest * 1e-4;
  }

  // Between which corners each place along an axis is, and how far on: the
  // same for all that share it.
  struct Between {
    size_t corner = 0;
    float along = 0.0f;
  };
  const auto betweenOf = [&](int axis, double first, double by, int64_t count) {
    std::vector<Between> all(static_cast<size_t>(count));
    for (size_t i = 0; i < all.size(); ++i) {
      const double at = (first + by * double(i) - low[axis]) / cell;
      const double from =
          std::clamp(std::floor(at), 0.0, double(corners[size_t(axis)]) - 2.0);
      all[i] = {size_t(from), float(at - from)};
    }
    return all;
  };
  // What a line along x has at the corners there, then what is between those:
  // as the shaders have it.
  std::vector<float> line(corners[0]);
  const auto takeLine = [&](const Between &y, const Between &z) {
    const size_t row = corners[0], slice = row * corners[1];
    const float *at = &values[y.corner * row + z.corner * slice];
    const float far = y.along * z.along, up = y.along - far, in = z.along - far;
    const float here = 1.0f - y.along - in;
    for (size_t x = 0; x < row; ++x)
      line[x] = here * at[x] + up * at[x + row] + in * at[x + slice] +
                far * at[x + slice + row];
  };

  // By how much of it is inside, not to look at far too many first.
  const double filled =
      double(std::ranges::count_if(values, [](float v) { return v < 0.0f; })) *
      std::pow(double(cell), 3.0);
  const double times = filled / (step.prod() * double(most));
  double wider = times > 1.2 ? std::cbrt(times) : 1.0;
  while (true) {
    const D by = step * wider;
    D first;
    std::array<int64_t, 3> lines;
    double all = 1.0;
    for (int axis = 0; axis < 3; ++axis) {
      const double from = about.min[axis], to = about.max[axis];
      const double fit =
          std::max(std::floor((to - from) / by[axis] + 1e-3), 1.0);
      const double one = (from + to) * 0.5 - (fit - 1.0) * 0.5 * by[axis];
      first[axis] = one + std::ceil((low[axis] - one) / by[axis]) * by[axis];
      const double count = std::max(
          std::floor((low[axis] + size[axis] - first[axis]) / by[axis]) + 1.0,
          0.0);
      lines[size_t(axis)] = int64_t(count);
      all *= count;
    }
    if (all > kMostTried) {
      wider *= std::max(std::cbrt(all / kMostTried), 1.02);
      continue;
    }
    inside.places.clear();
    const auto xs = betweenOf(0, first.x(), by.x(), lines[0]);
    const auto ys = betweenOf(1, first.y(), by.y(), lines[1]);
    const auto zs = betweenOf(2, first.z(), by.z(), lines[2]);
    for (size_t y = 0; y < ys.size(); ++y)
      for (size_t z = 0; z < zs.size(); ++z) {
        takeLine(ys[y], zs[z]);
        for (size_t x = 0; x < xs.size(); ++x) {
          const float from = line[xs[x].corner];
          const float to = line[xs[x].corner + 1];
          if (from + (to - from) * xs[x].along < 0.0f)
            inside.places.emplace_back(float(first.x() + by.x() * double(x)),
                                       float(first.y() + by.y() * double(y)),
                                       float(first.z() + by.z() * double(z)));
        }
      }
    if (inside.places.size() <= most)
      break;
    wider *=
        std::max(std::cbrt(double(inside.places.size()) / double(most)), 1.02);
  }
  inside.wider = float(wider);
  return inside;
}

std::shared_ptr<const PhDistanceField>
PhDistanceField::bake(const PhMesh3d &mesh, bool hull,
                      const std::atomic<bool> *stop) {
  Surface surface = surfaceOf(mesh);
  if (hull)
    if (Surface round = hullOf(surface); !round.triangles.empty())
      surface = std::move(round);
  if (surface.triangles.empty())
    return nullptr;

  V low = V::Constant(std::numeric_limits<float>::max()), high = -low;
  for (const Triangle &triangle : surface.triangles)
    for (const uint32_t corner : triangle) {
      low = low.cwiseMin(surface.points[corner]);
      high = high.cwiseMax(surface.points[corner]);
    }
  const V size = high - low;
  auto field = std::make_shared<PhDistanceField>();
  field->cell =
      std::max(size.maxCoeff() / kLongest, std::cbrt(size.prod() / kCells));
  if (!(field->cell > 0.0f) || !std::isfinite(field->cell))
    return nullptr;
  std::array<uint32_t, 3> &corners = field->corners;
  for (size_t axis = 0; axis < 3; ++axis)
    corners[axis] =
        uint32_t(std::ceil(size[int(axis)] / field->cell)) + 1 + 2 * kMargin;
  // The mesh in the middle.
  field->origin = PhVector3f(V(
      (low + high) * 0.5f - 0.5f * field->cell *
                                V(float(corners[0] - 1), float(corners[1] - 1),
                                  float(corners[2] - 1))));
  field->isSolid = isClosed(surface, size.maxCoeff());

  const auto stopped = [stop] { return stop && stop->load(); };
  const size_t slice = size_t{corners[0]} * corners[1];
  field->values.resize(slice * corners[2]);
  {
    Nearest nearest(surface, *field);
    std::vector<std::future<void>> parts;
    const uint32_t threads =
        std::clamp(std::thread::hardware_concurrency(), 1u, kThreads);
    for (uint32_t i = 0; i < threads; ++i)
      parts.push_back(std::async(std::launch::async, [&, i] {
        nearest.begin(corners[2] * i / threads, corners[2] * (i + 1) / threads,
                      stop);
      }));
    for (auto &part : parts)
      part.get();
    nearest.spread(field->values, stop);
  }
  if (stopped())
    return nullptr;

  std::array<std::vector<Crossing>, 3> crossings;
  for (int axis = 0; axis < 3; ++axis)
    crossings[size_t(axis)] = crossingsAlong(axis, surface, *field);
  std::vector<uint8_t> votes(field->values.size(), 0);
  // What the rows of two of the directions say: a small hole misleads one.
  if (field->isSolid)
    for (int axis = 0; axis < 3; ++axis)
      forRows(axis, crossings[size_t(axis)], *field,
              [&](size_t first, size_t step, uint32_t count, auto through) {
                int turns = 0;
                size_t next = 0;
                for (uint32_t i = 0; i < count; ++i) {
                  for (; next < through.size() && through[next].at <= float(i);
                       ++next)
                    turns += through[next].turn;
                  votes[first + i * step] += turns != 0 ? 1 : 0;
                }
              });
  // How much nearer a wall is to be for its thickness, where it is thinner
  // than the corners would see. Without an inside each surface is one.
  std::vector<float> nearer(field->values.size(), 0.0f);
  for (int axis = 0; axis < 3; ++axis)
    forRows(axis, crossings[size_t(axis)], *field,
            [&](size_t first, size_t step, uint32_t count, auto through) {
              int turns = 0;
              const Crossing *in = nullptr;
              for (const Crossing &out : through) {
                if (turns == 0)
                  in = &out;
                turns += field->isSolid ? out.turn : 0;
                // Two sides back to back, not those of an edge.
                if (turns != 0 ||
                    (in != &out && in->normal.dot(out.normal) > -0.5f))
                  continue;
                const float thick =
                    (out.at - in->at) * std::abs(in->normal[axis]);
                const float more = kHalfWall - 0.5f * thick;
                if (more <= 0.0f)
                  continue;
                const auto last = int64_t(count) - 1;
                const auto from = int64_t(std::floor(in->at));
                const auto to = int64_t(std::floor(out.at)) + 1;
                for (int64_t i = std::max(from, int64_t(0));
                     i <= std::min(to, last); ++i) {
                  float &most = nearer[first + size_t(i) * step];
                  most = std::max(most, more);
                }
              }
            });
  for (size_t i = 0; i < field->values.size(); ++i)
    field->values[i] = (votes[i] >= 2 ? -field->values[i] : field->values[i]) -
                       nearer[i] * field->cell;
  return field;
}

// ── PhDistanceFieldBaker ────────────────────────────────────────────────────

PhDistanceFieldBaker::~PhDistanceFieldBaker() { stop(); }

void PhDistanceFieldBaker::stop() {
  if (!_next.valid())
    return;
  _stop = true;
  _next.wait();
  _next = {};
  _stop = false;
}

std::shared_ptr<const PhDistanceField>
PhDistanceFieldBaker::of(const std::shared_ptr<const PhMesh3d> &mesh,
                         bool hull) {
  if (!mesh) {
    stop();
    _field.reset();
    _made = {};
    return nullptr;
  }
  const bool waits = PhShowClock::isDriven();
  const auto take = [this] {
    _field = _next.get();
    _made = std::exchange(_making, {});
  };
  if (_next.valid() && (waits || _next.wait_for(std::chrono::seconds(0)) ==
                                     std::future_status::ready))
    take();
  // One at a time: a mesh that changes with every frame would otherwise have
  // ever more of them under way.
  if (!_made.is(mesh, hull) && !_next.valid()) {
    _making = {mesh, hull};
    _next = std::async(std::launch::async, [this, mesh, hull] {
      return PhDistanceField::bake(*mesh, hull, &_stop);
    });
    if (waits)
      take();
  }
  return _field;
}
