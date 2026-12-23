#include "core/PhMeshRebuild.hpp"

#include "core/PhMeshParts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Eigen/Geometry>
#include <tesselator.h>

using namespace PhMeshParts;
using Eigen::Vector3f;

namespace {

bool isSurface(const PhMeshRebuild::Mesh &mesh) {
  return mesh && mesh->isValid() &&
         mesh->topology() == PhMesh3d::Topology::Triangles;
}

using Segment = std::pair<uint32_t, uint32_t>;

// Segments one after the other until they come round. What touches itself at a
// point is a ring on either side of it. `left` counts those that end somewhere.
std::vector<std::vector<uint32_t>> ringsOf(const std::vector<Segment> &segments,
                                           int &left) {
  std::unordered_map<uint32_t, std::vector<uint32_t>> to;
  for (const auto &[a, b] : segments)
    to[a].push_back(b);
  std::vector<std::vector<uint32_t>> rings;
  for (const auto &[start, unused] : segments) {
    while (!to[start].empty()) {
      std::vector<uint32_t> path{start};
      std::unordered_map<uint32_t, size_t> place{{start, 0}};
      for (;;) {
        auto &next = to[path.back()];
        if (next.empty()) {
          ++left;
          break;
        }
        const uint32_t here = next.back();
        next.pop_back();
        const auto [seen, isNew] = place.try_emplace(here, path.size());
        if (isNew) {
          path.push_back(here);
          continue;
        }
        const size_t from = seen->second;
        if (path.size() - from > 2)
          rings.emplace_back(path.begin() + static_cast<ptrdiff_t>(from),
                             path.end());
        for (size_t i = from + 1; i < path.size(); ++i)
          place.erase(path[i]);
        path.resize(from + 1);
        if (from == 0)
          break;
      }
    }
  }
  return rings;
}

// Triangles within the rings, counterclockwise about `normal`: each corner a
// point of `at`, or one that is new, where rings cross, and is put there. Parts
// that overlap are one, and a ring the other way round is a hole.
std::vector<uint32_t> filled(const std::vector<std::vector<uint32_t>> &rings,
                             std::vector<Vector3f> &at,
                             const Vector3f &normal) {
  std::vector<uint32_t> out;
  TESStesselator *tess = tessNewTess(nullptr);
  if (!tess)
    return out;
  // Rather than slivers between points in one line.
  tessSetOption(tess, TESS_CONSTRAINED_DELAUNAY_TRIANGULATION, 1);
  std::vector<uint32_t> given;
  // As the library was built, which it cannot tell of what it is given.
  std::vector<TESSreal> numbers;
  for (const auto &ring : rings) {
    numbers.clear();
    for (const uint32_t point : ring) {
      given.push_back(point);
      numbers.insert(numbers.end(), at[point].data(), at[point].data() + 3);
    }
    tessAddContour(tess, 3, numbers.data(), sizeof(TESSreal) * 3,
                   static_cast<int>(ring.size()));
  }
  const TESSreal way[3] = {normal.x(), normal.y(), normal.z()};
  if (tessTesselate(tess, TESS_WINDING_NONZERO, TESS_POLYGONS, 3, 3, way)) {
    const TESSreal *vertices = tessGetVertices(tess);
    const TESSindex *numbersOf = tessGetVertexIndices(tess);
    const int vertexCount = tessGetVertexCount(tess);
    std::vector<uint32_t> pointOf;
    for (int i = 0; i < vertexCount; ++i) {
      if (numbersOf[i] != TESS_UNDEF) {
        pointOf.push_back(given[static_cast<size_t>(numbersOf[i])]);
        continue;
      }
      pointOf.push_back(static_cast<uint32_t>(at.size()));
      at.emplace_back(static_cast<float>(vertices[i * 3]),
                      static_cast<float>(vertices[i * 3 + 1]),
                      static_cast<float>(vertices[i * 3 + 2]));
    }
    const TESSindex *triangles = tessGetElements(tess);
    for (int i = 0; i < tessGetElementCount(tess) * 3; i += 3) {
      if (triangles[i] == TESS_UNDEF || triangles[i + 1] == TESS_UNDEF ||
          triangles[i + 2] == TESS_UNDEF)
        continue;
      for (int k = 0; k < 3; ++k)
        out.push_back(pointOf[static_cast<size_t>(triangles[i + k])]);
    }
  }
  tessDeleteTess(tess);
  return out;
}

// Triangles of points as a flat face that is added to a mesh.
void addFace(Soup &soup, const std::vector<uint32_t> &triangles,
             const std::vector<Vector3f> &at,
             const std::vector<PhColor> &colorOf, const Vector3f &normal,
             uint32_t slot) {
  if (triangles.empty())
    return;
  int axis = 0;
  normal.cwiseAbs().maxCoeff(&axis);
  const Vector3f along =
      Vector3f::Unit((axis + 1) % 3).cross(normal).normalized();
  const Vector3f up = normal.cross(along);
  std::unordered_map<uint32_t, uint32_t> vertexOf;
  soup.ranges.push_back({static_cast<uint32_t>(soup.indices.size()),
                         static_cast<uint32_t>(triangles.size()), 0, slot});
  for (const uint32_t point : triangles) {
    const auto [held, added] = vertexOf.try_emplace(
        point, static_cast<uint32_t>(soup.vertices.size()));
    if (added)
      soup.vertices.push_back(
          {PhVector3f(at[point]), PhVector3f(normal),
           point < colorOf.size() ? colorOf[point]
                                  : PhColor(1.0f, 1.0f, 1.0f, 1.0f),
           PhVector2f(at[point].dot(along), -at[point].dot(up))});
    soup.indices.push_back(held->second);
  }
}

Vertex mixed(const Vertex &a, const Vertex &b, float t) {
  Vertex out;
  out.position = PhVector3f(
      Vector3f(a.position.toEigen() * (1.0f - t) + b.position.toEigen() * t));
  const Vector3f normal =
      a.normal.toEigen() * (1.0f - t) + b.normal.toEigen() * t;
  out.normal = normal.squaredNorm() > 1e-20f
                   ? PhVector3f(Vector3f(normal.normalized()))
                   : a.normal;
  out.color = PhColor(
      std::lerp(a.color.r, b.color.r, t), std::lerp(a.color.g, b.color.g, t),
      std::lerp(a.color.b, b.color.b, t), std::lerp(a.color.a, b.color.a, t));
  out.texCoord = PhVector2f(std::lerp(a.texCoord.x(), b.texCoord.x(), t),
                            std::lerp(a.texCoord.y(), b.texCoord.y(), t));
  return out;
}

// What is on the side of the plane that `normal` points to stays.
Soup clipped(const Soup &soup, const Vector3f &normal, float offset, bool close,
             uint32_t slot, float winding, int &left) {
  const Points points = pointsOf(soup.vertices);
  std::vector<float> above(points.at.size());
  float most = 0.0f;
  for (const Vector3f &at : points.at)
    most = std::max(most, at.cwiseAbs().maxCoeff());
  const float near = std::max(most, std::abs(offset)) * 2e-6f;
  for (size_t p = 0; p < above.size(); ++p) {
    above[p] = points.at[p].dot(normal) - offset;
    if (std::abs(above[p]) <= near)
      above[p] = 0.0f;
  }

  Soup out;
  std::vector<uint32_t> kept(soup.vertices.size(), kNone);
  // The points of the cut are numbered after those there were.
  std::vector<Vector3f> at = points.at;
  std::vector<PhColor> colorOf(at.size());
  Pairs cutPoints(64), cutVertices(64);
  std::vector<Segment> segments;
  struct Corner {
    uint32_t vertex, point;
    bool isOnPlane;
  };
  const auto whole = [&](uint32_t v) {
    if (kept[v] == kNone) {
      kept[v] = static_cast<uint32_t>(out.vertices.size());
      out.vertices.push_back(soup.vertices[v]);
      colorOf[points.of[v]] = soup.vertices[v].color;
    }
    return Corner{kept[v], points.of[v], above[points.of[v]] == 0.0f};
  };
  const auto between = [&](uint32_t a, uint32_t b) {
    // The same way round whichever triangle asks, or they would not meet.
    if (points.of[a] > points.of[b])
      std::swap(a, b);
    const float da = above[points.of[a]], db = above[points.of[b]];
    const float t = da / (da - db);
    bool added = false;
    uint32_t &point = cutPoints.at(points.of[a], points.of[b], added);
    if (added) {
      point = static_cast<uint32_t>(at.size());
      at.push_back(points.at[points.of[a]] * (1.0f - t) +
                   points.at[points.of[b]] * t);
      colorOf.push_back(mixed(soup.vertices[a], soup.vertices[b], t).color);
    }
    uint32_t &vertex = cutVertices.at(a, b, added);
    if (added) {
      vertex = static_cast<uint32_t>(out.vertices.size());
      out.vertices.push_back(mixed(soup.vertices[a], soup.vertices[b], t));
      out.vertices.back().position = PhVector3f(at[point]);
    }
    return Corner{vertex, point, true};
  };

  for (const auto &range : soup.ranges) {
    const auto first = static_cast<uint32_t>(out.indices.size());
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      std::array<uint32_t, 3> corner;
      std::array<float, 3> side;
      for (uint32_t k = 0; k < 3; ++k) {
        corner[k] = soup.indices[i + k];
        side[k] = above[points.of[corner[k]]];
      }
      const float highest = std::ranges::max(side);
      const float lowest = std::ranges::min(side);
      // One that lies in the plane is where the cut is closed.
      if (highest < 0.0f || (highest == 0.0f && (lowest < 0.0f || close)))
        continue;
      std::array<Corner, 4> polygon;
      size_t count = 0;
      for (size_t k = 0; k < 3; ++k) {
        const size_t next = (k + 1) % 3;
        if (side[k] >= 0.0f)
          polygon[count++] = whole(corner[k]);
        if (side[k] * side[next] < 0.0f)
          polygon[count++] = between(corner[k], corner[next]);
      }
      for (size_t k = 1; k + 1 < count; ++k)
        for (const Corner &one : {polygon[0], polygon[k], polygon[k + 1]})
          out.indices.push_back(one.vertex);
      if (highest > 0.0f)
        for (size_t k = 0; k < count; ++k) {
          const Corner &a = polygon[k], &b = polygon[(k + 1) % count];
          if (a.isOnPlane && b.isOnPlane && a.point != b.point)
            segments.emplace_back(a.point, b.point);
        }
    }
    const auto many = static_cast<uint32_t>(out.indices.size()) - first;
    if (many > 0)
      out.ranges.push_back({first, many, 0, range.materialSlotIndex});
  }
  if (!close || segments.empty())
    return out;

  // Where two triangles only touch the plane with the edge between them, there
  // is nothing open.
  Pairs held(segments.size());
  std::vector<int> times;
  for (const auto &[a, b] : segments) {
    bool added = false;
    uint32_t &number = held.at(a, b, added);
    if (added) {
      number = static_cast<uint32_t>(times.size());
      times.push_back(0);
    }
    times[number] += a < b ? 1 : -1;
  }
  std::vector<Segment> open;
  for (const auto &[a, b] : segments) {
    bool added = false;
    int &time = times[held.at(a, b, added)];
    if (a < b ? time > 0 : time < 0) {
      open.emplace_back(a, b);
      time -= a < b ? 1 : -1;
    }
  }
  const auto rings = ringsOf(open, left);
  if (!rings.empty()) {
    const auto triangles = filled(rings, at, -normal * winding);
    addFace(out, triangles, at, colorOf, -normal, slot);
  }
  return out;
}

struct Nearest {
  float squared = 0.0f;
  std::array<float, 3> share{}; // of its corners
};
// Ericson, Real-Time Collision Detection, 5.1.5.
Nearest nearestOn(const Vector3f &a, const Vector3f &b, const Vector3f &c,
                  const Vector3f &p) {
  const auto made = [&](float v, float w) {
    return Nearest{(a + (b - a) * v + (c - a) * w - p).squaredNorm(),
                   {1.0f - v - w, v, w}};
  };
  const Vector3f ab = b - a, ac = c - a, ap = p - a;
  const float d1 = ab.dot(ap), d2 = ac.dot(ap);
  if (d1 <= 0.0f && d2 <= 0.0f)
    return made(0.0f, 0.0f);
  const Vector3f bp = p - b;
  const float d3 = ab.dot(bp), d4 = ac.dot(bp);
  if (d3 >= 0.0f && d4 <= d3)
    return made(1.0f, 0.0f);
  const float vc = d1 * d4 - d3 * d2;
  if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f)
    return made(d1 / std::max(d1 - d3, 1e-30f), 0.0f);
  const Vector3f cp = p - c;
  const float d5 = ab.dot(cp), d6 = ac.dot(cp);
  if (d6 >= 0.0f && d5 <= d6)
    return made(0.0f, 1.0f);
  const float vb = d5 * d2 - d1 * d6;
  if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f)
    return made(0.0f, d2 / std::max(d2 - d6, 1e-30f));
  const float va = d3 * d6 - d5 * d4;
  if (va <= 0.0f && d4 - d3 >= 0.0f && d5 - d6 >= 0.0f) {
    const float w = (d4 - d3) / std::max((d4 - d3) + (d5 - d6), 1e-30f);
    return made(1.0f - w, w);
  }
  const float whole = 1.0f / std::max(va + vb + vc, 1e-30f);
  return made(vb * whole, vc * whole);
}

} // namespace

namespace PhMeshRebuild {

Mesh cut(const Mesh &mesh, const Slab &slab, bool close, uint32_t slot,
         int *left) {
  if (left)
    *left = 0;
  Vector3f way = slab.way.toEigen();
  if (!isSurface(mesh) || !way.allFinite() || way.squaredNorm() < 1e-20f)
    return mesh;
  way.normalize();
  float low = kNowhere, high = -kNowhere;
  for (const Vertex &vertex : mesh->vertices()) {
    const float at = vertex.position.toEigen().dot(way);
    low = std::min(low, at);
    high = std::max(high, at);
  }
  const bool cutsLow = slab.from > low, cutsHigh = slab.to < high;
  if (!cutsLow && !cutsHigh)
    return mesh;
  if (slab.from >= high || slab.to <= low || slab.from >= slab.to)
    return std::make_shared<PhMesh3d>();
  Soup soup = soupOf(*mesh);
  const float winding = windingOf(soup);
  int open = 0;
  if (cutsLow)
    soup = clipped(soup, way, slab.from, close, slot, winding, open);
  if (cutsHigh)
    soup = clipped(soup, -way, -slab.to, close, slot, winding, open);
  if (left)
    *left = open;
  if (soup.indices.empty())
    return std::make_shared<PhMesh3d>();
  return meshOf(soup.vertices, soup.indices, soup.ranges);
}

Mesh closeHoles(const Mesh &mesh, int mostEdges, Holes *holes) {
  Holes count;
  if (holes)
    *holes = count;
  if (!isSurface(mesh))
    return mesh;
  Soup soup = soupOf(*mesh);
  const float winding = windingOf(soup);
  Points points = pointsOf(soup.vertices);
  const Edges edges = edgesOf(soup.indices, points.of);
  std::vector<Segment> open;
  std::unordered_map<uint32_t, uint32_t> slotAt; // by a point of the edge
  std::vector<PhColor> colorOf(points.at.size());
  for (size_t v = 0; v < soup.vertices.size(); ++v)
    colorOf[points.of[v]] = soup.vertices[v].color;
  for (const Edge &edge : edges.all) {
    if (edge.faces % 2 == 0 || edge.a == edge.b)
      continue;
    const uint32_t corner = edge.corners[0];
    const uint32_t next = corner % 3 == 2 ? corner - 2 : corner + 1;
    const uint32_t a = points.of[soup.indices[corner]],
                   b = points.of[soup.indices[next]];
    // The face over it goes round the other way.
    open.emplace_back(b, a);
    for (const auto &range : soup.ranges)
      if (corner >= range.firstIndex &&
          corner < range.firstIndex + range.indexCount)
        slotAt[b] = range.materialSlotIndex;
  }
  int left = 0;
  const auto rings = ringsOf(open, left);
  count.found = static_cast<int>(rings.size()) + left;
  for (const auto &ring : rings) {
    if (mostEdges > 0 && ring.size() > static_cast<size_t>(mostEdges))
      continue;
    Vector3f middle = Vector3f::Zero(), normal = Vector3f::Zero();
    for (const uint32_t point : ring)
      middle += points.at[point];
    middle /= static_cast<float>(ring.size());
    for (size_t i = 0; i < ring.size(); ++i)
      normal += (points.at[ring[i]] - middle)
                    .cross(points.at[ring[(i + 1) % ring.size()]] - middle);
    if (normal.squaredNorm() < 1e-30f)
      continue; // a slit
    normal.normalize();
    const size_t had = points.at.size();
    auto triangles = filled({ring}, points.at, normal);
    // Seen from there it goes across itself: from the middle, then.
    if (points.at.size() != had || triangles.size() / 3 != ring.size() - 2) {
      points.at.resize(had);
      triangles.clear();
      for (size_t i = 0; i < ring.size(); ++i)
        triangles.insert(triangles.end(), {ring[i], ring[(i + 1) % ring.size()],
                                           static_cast<uint32_t>(had)});
      points.at.push_back(middle);
    }
    addFace(soup, triangles, points.at, colorOf, normal * winding,
            slotAt[ring.front()]);
    points.at.resize(had);
    ++count.closed;
  }
  if (holes)
    *holes = count;
  return count.closed == 0 ? mesh
                           : meshOf(soup.vertices, soup.indices, soup.ranges);
}

Mesh remesh(const Mesh &mesh, float cell, float grow, int mostCells,
            float *used) {
  if (used)
    *used = cell;
  if (!isSurface(mesh))
    return mesh;
  const Soup soup = soupOf(*mesh);
  const PhAABB &bounds = mesh->localBounds();
  grow = std::max(grow, 0.0f);
  Vector3f low = bounds.min.toEigen(), high = bounds.max.toEigen();
  if (!low.allFinite() || !high.allFinite())
    return mesh;
  cell = std::max({cell, 1e-5f,
                   ((high - low).maxCoeff() + 2.0f * grow) /
                       float(std::max(mostCells, 4))});
  if (used)
    *used = cell;
  low -= Vector3f::Constant(grow + cell * 1.5f);
  high += Vector3f::Constant(grow + cell * 1.5f);
  Grid grid(low, high, cell);

  // How far the nearest triangle is, close to it, and which that is.
  const float reach = cell * 2.5f;
  std::vector<float> &field = grid.field;
  std::ranges::fill(field, reach * reach);
  std::vector<uint32_t> nearest(field.size(), kNone);
  const auto at = [&](uint32_t i) {
    return Vector3f(soup.vertices[soup.indices[i]].position.toEigen());
  };
  for (uint32_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const Vector3f a = at(i), b = at(i + 1), c = at(i + 2);
    const Vector3f normal = (b - a).cross(c - a);
    const float area = normal.norm();
    const Vector3f lowest = a.cwiseMin(b).cwiseMin(c);
    const Vector3f highest = a.cwiseMax(b).cwiseMax(c);
    const auto held = [&](const Vector3f &place) {
      return Eigen::Vector3i(((place - grid.low) / cell)
                                 .array()
                                 .floor()
                                 .cast<int>()
                                 .max(0)
                                 .min(grid.size.array() - 1));
    };
    const Eigen::Vector3i from = held(lowest - Vector3f::Constant(reach)),
                          to = held(highest + Vector3f::Constant(reach));
    for (int z = from.z(); z <= to.z(); ++z)
      for (int y = from.y(); y <= to.y(); ++y)
        for (int x = from.x(); x <= to.x(); ++x) {
          const Vector3f place = grid.place(x, y, z);
          const size_t here = grid.at(x, y, z);
          // Most of a large one's box is far off its plane.
          if (area > 0.0f) {
            const float off = normal.dot(place - a) / area;
            if (off * off >= field[here])
              continue;
          }
          const float squared = nearestOn(a, b, c, place).squared;
          if (squared < field[here]) {
            field[here] = squared;
            nearest[here] = i;
          }
        }
  }

  // Within is where a line comes in more often than it goes out. Lines along
  // all three axes say, and two of them have it: one that slips through a hole
  // is outvoted. They run a little beside the corners, off the edges of what
  // was built on round numbers.
  std::vector<uint8_t> votes(field.size(), 0);
  for (int axis = 0; axis < 3; ++axis) {
    const int u = (axis + 1) % 3, v = (axis + 2) % 3;
    const float du = cell * 0.00137f, dv = cell * 0.00211f;
    struct Crossing {
      size_t line;
      float at;
      int turn;
    };
    std::vector<Crossing> crossings;
    for (uint32_t i = 0; i + 2 < soup.indices.size(); i += 3) {
      const Vector3f a = at(i), b = at(i + 1), c = at(i + 2);
      const auto side = [&](const Vector3f &p, const Vector3f &q, double pu,
                            double pv) {
        return (double(q[u]) - p[u]) * (pv - p[v]) -
               (double(q[v]) - p[v]) * (pu - p[u]);
      };
      const double whole = side(a, b, c[u], c[v]);
      if (whole == 0.0)
        continue;
      const auto range = [&](int along, float shift) {
        const float least = std::min({a[along], b[along], c[along]});
        const float most = std::max({a[along], b[along], c[along]});
        return std::pair(
            std::max(0,
                     int(std::floor((least - shift - grid.low[along]) / cell))),
            std::min(grid.size[along] - 1,
                     int(std::ceil((most - shift - grid.low[along]) / cell))));
      };
      const auto [firstU, lastU] = range(u, du);
      const auto [firstV, lastV] = range(v, dv);
      for (int q = firstV; q <= lastV; ++q)
        for (int p = firstU; p <= lastU; ++p) {
          const double pu = double(grid.low[u]) + double(p) * cell + du;
          const double pv = double(grid.low[v]) + double(q) * cell + dv;
          const double c0 = side(b, c, pu, pv) / whole,
                       c1 = side(c, a, pu, pv) / whole,
                       c2 = side(a, b, pu, pv) / whole;
          if (c0 < 0.0 || c1 < 0.0 || c2 < 0.0)
            continue;
          crossings.push_back(
              {size_t(q) * grid.size[u] + p,
               float(c0 * a[axis] + c1 * b[axis] + c2 * c[axis]),
               whole > 0.0 ? 1 : -1});
        }
    }
    std::ranges::sort(crossings, [](const Crossing &a, const Crossing &b) {
      return a.line != b.line ? a.line < b.line : a.at < b.at;
    });
    for (size_t i = 0; i < crossings.size();) {
      size_t end = i;
      int balance = 0;
      while (end < crossings.size() && crossings[end].line == crossings[i].line)
        balance += crossings[end++].turn;
      const bool isClosed = balance == 0;
      const int p = int(crossings[i].line % grid.size[u]),
                q = int(crossings[i].line / grid.size[u]);
      int turns = 0;
      size_t next = i;
      for (int k = 0; k < grid.size[axis] && isClosed; ++k) {
        const float place = grid.low[axis] + float(k) * cell;
        while (next < end && crossings[next].at <= place)
          turns += crossings[next++].turn;
        if (turns == 0)
          continue;
        Eigen::Vector3i corner;
        corner[axis] = k;
        corner[u] = p;
        corner[v] = q;
        ++votes[grid.at(corner.x(), corner.y(), corner.z())];
      }
      i = end;
    }
  }
  // Further out, where it grows to, what is nearest to one place is nearest to
  // the one beside it, or nearly so: told from place to place, as long as that
  // brings it nearer.
  if (grow > 0.0f) {
    const float most = grow + cell * 2.5f;
    std::vector<uint32_t> now, next;
    for (size_t i = 0; i < field.size(); ++i) {
      if (nearest[i] != kNone)
        now.push_back(static_cast<uint32_t>(i));
      else
        field[i] = most * most;
    }
    const std::array<size_t, 3> strides = {
        1, size_t(grid.size.x()), size_t(grid.size.x()) * grid.size.y()};
    while (!now.empty()) {
      next.clear();
      for (const uint32_t here : now) {
        const std::array<int, 3> place = {
            int(here % grid.size.x()),
            int(here / strides[1] % size_t(grid.size.y())),
            int(here / strides[2])};
        const uint32_t i = nearest[here];
        const Vector3f a = at(i), b = at(i + 1), c = at(i + 2);
        for (int axis = 0; axis < 3; ++axis)
          for (const int step : {-1, 1}) {
            std::array<int, 3> to = place;
            to[axis] += step;
            if (to[axis] < 0 || to[axis] >= grid.size[axis])
              continue;
            const size_t there = grid.at(to[0], to[1], to[2]);
            if (votes[there] >= 2 || nearest[there] == i)
              continue; // within there is nothing to grow to
            const float squared =
                nearestOn(a, b, c, grid.place(to[0], to[1], to[2])).squared;
            if (squared < field[there]) {
              field[there] = squared;
              nearest[there] = i;
              next.push_back(static_cast<uint32_t>(there));
            }
          }
      }
      now.swap(next);
    }
  }
  for (size_t i = 0; i < field.size(); ++i) {
    const float far = std::sqrt(field[i]);
    field[i] = (votes[i] >= 2 ? far : -far) + grow;
  }

  return grid.surface([&](const Vector3f &place) {
    Vertex vertex = vertexAt(place, -grid.rise(place));
    const Eigen::Vector3i here =
        ((place - grid.low) / cell).array().round().cast<int>();
    if (const uint32_t i = nearest[grid.at(here.x(), here.y(), here.z())];
        i != kNone) {
      const auto share = nearestOn(at(i), at(i + 1), at(i + 2), place).share;
      PhColor color(0.0f, 0.0f, 0.0f, 0.0f);
      for (uint32_t k = 0; k < 3; ++k) {
        const PhColor &one = soup.vertices[soup.indices[i + k]].color;
        color.r += one.r * share[k];
        color.g += one.g * share[k];
        color.b += one.b * share[k];
        color.a += one.a * share[k];
      }
      vertex.color = color;
    }
    return vertex;
  });
}

Mesh join(std::span<const Part> parts) {
  Soup all;
  float winding = 0.0f;
  for (const Part &part : parts) {
    if (!isSurface(part.mesh))
      continue;
    const Eigen::Matrix4f place = part.place.toEigen();
    if (!place.allFinite())
      continue;
    Soup soup = soupOf(*part.mesh);
    const Eigen::Matrix3f shape = place.topLeftCorner<3, 3>();
    // The cofactors: the inverse transpose, but for its size, and there even
    // where the shape is flat.
    Eigen::Matrix3f turn;
    turn.col(0) = shape.col(1).cross(shape.col(2));
    turn.col(1) = shape.col(2).cross(shape.col(0));
    turn.col(2) = shape.col(0).cross(shape.col(1));
    if (shape.determinant() < 0.0f)
      turn = -turn;
    for (Vertex &vertex : soup.vertices) {
      vertex.position = PhVector3f(Vector3f(shape * vertex.position.toEigen() +
                                            place.topRightCorner<3, 1>()));
      const Vector3f normal = turn * vertex.normal.toEigen();
      if (normal.squaredNorm() > 1e-30f)
        vertex.normal = PhVector3f(Vector3f(normal.normalized()));
    }
    const float own = windingOf(soup);
    if (winding == 0.0f)
      winding = own;
    if (own != winding)
      for (size_t i = 0; i + 2 < soup.indices.size(); i += 3)
        std::swap(soup.indices[i + 1], soup.indices[i + 2]);
    const auto vertices = static_cast<uint32_t>(all.vertices.size());
    const auto indices = static_cast<uint32_t>(all.indices.size());
    all.vertices.insert(all.vertices.end(), soup.vertices.begin(),
                        soup.vertices.end());
    for (const uint32_t index : soup.indices)
      all.indices.push_back(index + vertices);
    for (auto range : soup.ranges) {
      range.firstIndex += indices;
      range.materialSlotIndex += part.slots;
      if (range.indexCount > 0)
        all.ranges.push_back(range);
    }
  }
  if (all.indices.empty())
    return std::make_shared<PhMesh3d>();
  return meshOf(all.vertices, all.indices, all.ranges);
}

Mesh surfaceOf(const std::function<double(const PhVector3f &)> &solid,
               const PhVector3f &size, float cell, int mostCells, float *used) {
  if (used)
    *used = cell;
  const Vector3f half = size.toEigen().cwiseAbs() * 0.5f;
  if (!half.allFinite() || half.minCoeff() <= 0.0f)
    return std::make_shared<PhMesh3d>();
  cell = std::max(
      {cell, 1e-5f, half.maxCoeff() * 2.0f / float(std::max(mostCells, 4))});
  if (used)
    *used = cell;
  // Corners beside the sides of the box and not on them.
  const Vector3f around = half + Vector3f::Constant(cell * 1.4f);
  Grid grid(-around, around, cell);
  double sum = 0.0;
  size_t count = 0;
  const auto within = [&](const Vector3f &place) {
    return (half - place.cwiseAbs()).minCoeff();
  };
  size_t i = 0;
  for (int z = 0; z < grid.size.z(); ++z)
    for (int y = 0; y < grid.size.y(); ++y)
      for (int x = 0; x < grid.size.x(); ++x, ++i) {
        // As it is at the nearest place in the box: what is beyond may not
        // even be a number.
        const Vector3f place =
            grid.place(x, y, z).cwiseMax(-half).cwiseMin(half);
        const double value = solid(PhVector3f(place));
        const bool isOne = std::isfinite(value);
        grid.field[i] =
            isOne ? static_cast<float>(std::clamp(value, -1e30, 1e30)) : -1.0f;
        if (isOne) {
          sum += std::min(std::abs(value), 1e30);
          ++count;
        }
      }
  // The box as steep as what is in it, so that the two meet where they do.
  const float steep =
      std::max(static_cast<float>(
                   sum / static_cast<double>(std::max<size_t>(count, 1))),
               1e-6f) /
      cell;
  i = 0;
  for (int z = 0; z < grid.size.z(); ++z)
    for (int y = 0; y < grid.size.y(); ++y)
      for (int x = 0; x < grid.size.x(); ++x, ++i)
        grid.field[i] =
            std::min(grid.field[i], within(grid.place(x, y, z)) * steep);
  return grid.surface([&](const Vector3f &place) {
    return vertexAt(place, -grid.rise(place));
  });
}

Mesh layOut(const Mesh &mesh, Layout layout, int axis, bool fit,
            const PhVector2f &repeat) {
  if (!isSurface(mesh))
    return mesh;
  axis = std::clamp(axis, 0, 2);
  Soup soup = soupOf(*mesh);
  const Vector3f low = mesh->localBounds().min.toEigen(),
                 high = mesh->localBounds().max.toEigen();
  const Vector3f middle = (low + high) * 0.5f;
  const auto share = [&](float value, int of) {
    const float length = high[of] - low[of];
    return length > 0.0f ? (value - low[of]) / length : 0.5f;
  };
  // Seen from the end of an axis, upright: to the right, and down.
  const auto thrown = [&](const Vector3f &at, int from, bool back) {
    const int right = from == 0 ? 2 : 0, down = from == 1 ? 2 : 1;
    const bool mirrored = from == 0 ? !back : from == 2 && back;
    const bool upwards = from == 1 ? back : true;
    if (fit) {
      const float u = share(at[right], right), v = share(at[down], down);
      return Eigen::Vector2f(mirrored ? 1.0f - u : u, upwards ? 1.0f - v : v);
    }
    return Eigen::Vector2f(mirrored ? -at[right] : at[right],
                           upwards ? -at[down] : at[down]);
  };

  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  indices.reserve(soup.indices.size());
  // One for each place in the picture that a vertex has.
  std::unordered_map<uint64_t, std::vector<uint32_t>> made;
  const auto put = [&](uint32_t v, const Eigen::Vector2f &uv) {
    Vertex vertex = soup.vertices[v];
    vertex.texCoord = PhVector2f(uv.x() * repeat.x(), uv.y() * repeat.y());
    auto &others = made[v];
    for (const uint32_t other : others)
      if (std::abs(vertices[other].texCoord.x() - vertex.texCoord.x()) <
              1e-5f &&
          std::abs(vertices[other].texCoord.y() - vertex.texCoord.y()) < 1e-5f)
        return other;
    others.push_back(static_cast<uint32_t>(vertices.size()));
    vertices.push_back(vertex);
    return others.back();
  };

  const float winding = windingOf(soup);
  const int side = (axis + 1) % 3, other = (axis + 2) % 3;
  const float turn = 2.0f * std::numbers::pi_v<float>;
  const float wide =
      std::max(high[side] - low[side], high[other] - low[other]) * 0.5f;
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    std::array<Vector3f, 3> at;
    for (size_t k = 0; k < 3; ++k)
      at[k] = soup.vertices[soup.indices[i + k]].position.toEigen();
    std::array<Eigen::Vector2f, 3> uv;
    if (layout == Layout::Flat || layout == Layout::Box) {
      int from = axis;
      bool back = false;
      if (layout == Layout::Box) {
        const Vector3f normal = (at[1] - at[0]).cross(at[2] - at[0]) * winding;
        normal.cwiseAbs().maxCoeff(&from);
        back = normal[from] < 0.0f;
      }
      for (size_t k = 0; k < 3; ++k)
        uv[k] = thrown(at[k], from, back);
    } else {
      std::array<bool, 3> isPole{};
      std::optional<float> before;
      for (size_t k = 0; k < 3; ++k) {
        const Vector3f off = at[k] - middle;
        const float radius = std::hypot(off[side], off[other]);
        isPole[k] = radius <= wide * 1e-4f;
        float u = std::atan2(off[other], off[side]) / turn + 0.5f;
        // Across the seam it goes on.
        if (!isPole[k]) {
          if (before)
            u -= std::round(u - *before);
          else
            before = u;
        }
        const float up = off[axis];
        const float v = layout == Layout::Cylinder
                            ? 1.0f - share(at[k][axis], axis)
                            : std::atan2(radius, up) / (turn * 0.5f);
        uv[k] = {u, v};
      }
      // All of a picture's edge is in a pole: each triangle has its part.
      float sum = 0.0f;
      int many = 0;
      for (size_t k = 0; k < 3; ++k)
        if (!isPole[k]) {
          sum += uv[k].x();
          ++many;
        }
      for (size_t k = 0; k < 3; ++k) {
        if (isPole[k])
          uv[k].x() = many > 0 ? sum / float(many) : 0.5f;
        if (!fit) {
          uv[k].x() *= turn * wide;
          uv[k].y() *= layout == Layout::Cylinder ? high[axis] - low[axis]
                                                  : turn * 0.5f * wide;
        }
      }
    }
    for (size_t k = 0; k < 3; ++k)
      indices.push_back(put(soup.indices[i + k], uv[k]));
  }
  return meshOf(vertices, indices, soup.ranges);
}

} // namespace PhMeshRebuild
