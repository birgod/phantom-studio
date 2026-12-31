#include "core/PhMeshRebuild.hpp"

#include "core/PhMeshParts.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "math/PhNoise.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <iterator>
#include <numbers>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <Eigen/Geometry>

using namespace PhMeshParts;
using Eigen::Vector3f;

namespace {

bool isSurface(const PhMeshRebuild::Mesh &mesh) {
  return mesh && mesh->isValid() &&
         mesh->topology() == PhMesh3d::Topology::Triangles;
}

// The rim of an opening in a plane, not filled yet: its edges go round as those
// of the faces that end at it do.
struct Cap {
  Vector3f normal; // of the face that will close it
  uint32_t slot = 0;
  std::vector<Segment> edges;
};

// Triangles, and which of their vertices are in one place. That is kept from
// cut to cut: finding it out again takes longer than the cut, and what was one
// place might be two. So are the openings: filled before the next cut, it would
// break them up ever more.
struct Welded {
  Soup soup;
  Points points;
  std::vector<PhColor> colors; // by point
  std::vector<Cap> caps;

  bool isEmpty() const { return soup.indices.empty() && caps.empty(); }
};
Welded welded(Soup soup) {
  Welded out;
  out.points = pointsOf(soup.vertices);
  out.colors.resize(out.points.at.size());
  for (size_t v = 0; v < soup.vertices.size(); ++v)
    out.colors[out.points.of[v]] = soup.vertices[v].color;
  out.soup = std::move(soup);
  return out;
}

// The ring, either way round, as a fan about its middle, where all of it can be
// seen from there: so are most cuts, and it is far sooner done.
std::vector<uint32_t> fan(std::vector<uint32_t> ring, std::vector<Vector3f> &at,
                          const Vector3f &normal) {
  Vector3f middle = Vector3f::Zero();
  for (const uint32_t point : ring)
    middle += at[point];
  middle /= static_cast<float>(ring.size());
  float whole = 0.0f;
  for (size_t i = 0; i < ring.size(); ++i)
    whole += (at[ring[i]] - middle)
                 .cross(at[ring[(i + 1) % ring.size()]] - middle)
                 .dot(normal);
  if (whole < 0.0f)
    std::ranges::reverse(ring);
  double turned = 0.0;
  for (size_t i = 0; i < ring.size(); ++i) {
    const Vector3f a = at[ring[i]] - middle,
                   b = at[ring[(i + 1) % ring.size()]] - middle;
    const float area = a.cross(b).dot(normal);
    if (area <= 1e-6f * a.norm() * b.norm())
      return {};
    turned += std::atan2(area, a.dot(b));
  }
  if (turned > 3.0 * std::numbers::pi)
    return {};
  const auto last = static_cast<uint32_t>(at.size());
  at.push_back(middle);
  std::vector<uint32_t> out;
  out.reserve(ring.size() * 3);
  for (size_t i = 0; i < ring.size(); ++i)
    out.insert(out.end(), {ring[i], ring[(i + 1) % ring.size()], last});
  return out;
}

// Triangles of points as a flat face that is added to a mesh.
void addFace(Welded &mesh, const std::vector<uint32_t> &triangles,
             const Vector3f &normal, uint32_t slot) {
  if (triangles.empty())
    return;
  Soup &soup = mesh.soup;
  const std::vector<Vector3f> &at = mesh.points.at;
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
    if (added) {
      soup.vertices.push_back(
          {PhVector3f(at[point]), PhVector3f(normal),
           point < mesh.colors.size() ? mesh.colors[point]
                                      : PhColor(1.0f, 1.0f, 1.0f, 1.0f),
           PhVector2f(at[point].dot(along), -at[point].dot(up))});
      mesh.points.of.push_back(point);
    }
    soup.indices.push_back(held->second);
  }
}

PhColor mixed(const PhColor &a, const PhColor &b, float t) {
  return PhColor(std::lerp(a.r, b.r, t), std::lerp(a.g, b.g, t),
                 std::lerp(a.b, b.b, t), std::lerp(a.a, b.a, t));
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
  out.color = mixed(a.color, b.color, t);
  out.texCoord = PhVector2f(std::lerp(a.texCoord.x(), b.texCoord.x(), t),
                            std::lerp(a.texCoord.y(), b.texCoord.y(), t));
  return out;
}

// How far from a plane is still on it.
float nearOf(const Points &points, float offset) {
  float most = std::abs(offset);
  for (const Vector3f &at : points.at)
    most = std::max(most, at.cwiseAbs().maxCoeff());
  return most * 2e-6f;
}

// What is on the side of the plane that `normal` points to stays.
Welded clipped(const Welded &mesh, const Vector3f &normal, float offset,
               bool close, uint32_t slot) {
  const Soup &soup = mesh.soup;
  const Points &points = mesh.points;
  std::vector<float> above(points.at.size());
  const float near = nearOf(points, offset);
  for (size_t p = 0; p < above.size(); ++p) {
    above[p] = points.at[p].dot(normal) - offset;
    if (std::abs(above[p]) <= near)
      above[p] = 0.0f;
  }

  Welded out;
  std::vector<Vector3f> &at = out.points.at;
  std::vector<uint32_t> kept(soup.vertices.size(), kNone);
  std::vector<uint32_t> keptPoint(points.at.size(), kNone);
  Pairs cutPoints(64), cutVertices(64);
  std::vector<Segment> segments;
  struct Corner {
    uint32_t vertex, point;
    bool isOnPlane;
  };
  const auto put = [&](const Vertex &vertex, uint32_t point) {
    out.soup.vertices.push_back(vertex);
    out.points.of.push_back(point);
    return static_cast<uint32_t>(out.soup.vertices.size() - 1);
  };
  const auto wholePoint = [&](uint32_t point) {
    if (keptPoint[point] == kNone) {
      keptPoint[point] = static_cast<uint32_t>(at.size());
      at.push_back(points.at[point]);
      out.colors.push_back(mesh.colors[point]);
    }
    return keptPoint[point];
  };
  // The same whichever face asks, or they would not meet.
  const auto betweenPoints = [&](uint32_t a, uint32_t b) {
    if (a > b)
      std::swap(a, b);
    bool added = false;
    uint32_t &point = cutPoints.at(a, b, added);
    if (added) {
      const float t = above[a] / (above[a] - above[b]);
      point = static_cast<uint32_t>(at.size());
      at.push_back(points.at[a] * (1.0f - t) + points.at[b] * t);
      out.colors.push_back(mixed(mesh.colors[a], mesh.colors[b], t));
    }
    return point;
  };
  const auto whole = [&](uint32_t v) {
    const uint32_t before = points.of[v], point = wholePoint(before);
    if (kept[v] == kNone)
      kept[v] = put(soup.vertices[v], point);
    return Corner{kept[v], point, above[before] == 0.0f};
  };
  const auto between = [&](uint32_t a, uint32_t b) {
    if (points.of[a] > points.of[b])
      std::swap(a, b);
    const uint32_t point = betweenPoints(points.of[a], points.of[b]);
    bool added = false;
    uint32_t &vertex = cutVertices.at(a, b, added);
    if (added) {
      const float da = above[points.of[a]], db = above[points.of[b]];
      Vertex made = mixed(soup.vertices[a], soup.vertices[b], da / (da - db));
      made.position = PhVector3f(at[point]);
      vertex = put(made, point);
    }
    return Corner{vertex, point, true};
  };

  for (const auto &range : soup.ranges) {
    const auto first = static_cast<uint32_t>(out.soup.indices.size());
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
          out.soup.indices.push_back(one.vertex);
      if (highest > 0.0f)
        for (size_t k = 0; k < count; ++k) {
          const Corner &a = polygon[k], &b = polygon[(k + 1) % count];
          if (a.isOnPlane && b.isOnPlane && a.point != b.point)
            segments.emplace_back(a.point, b.point);
        }
    }
    const auto many = static_cast<uint32_t>(out.soup.indices.size()) - first;
    if (many > 0)
      out.soup.ranges.push_back({first, many, 0, range.materialSlotIndex});
  }
  // What was open before is cut as well, and what that takes off its rim is a
  // part of the new one.
  for (const Cap &cap : mesh.caps) {
    Cap rest{cap.normal, cap.slot, {}};
    std::vector<std::pair<uint32_t, int>> ends; // on the plane: more go out
    for (const auto &[a, b] : cap.edges) {
      if (above[a] <= 0.0f && above[b] <= 0.0f)
        continue;
      const uint32_t from =
                         above[a] < 0.0f ? betweenPoints(a, b) : wholePoint(a),
                     to = above[b] < 0.0f ? betweenPoints(a, b) : wholePoint(b);
      rest.edges.emplace_back(from, to);
      if (above[a] <= 0.0f)
        ends.emplace_back(from, 1);
      if (above[b] <= 0.0f)
        ends.emplace_back(to, -1);
    }
    // Along the line it was cut at, from where it goes in to where it comes
    // out.
    const Vector3f along = cap.normal.cross(normal);
    std::ranges::sort(ends, {}, [&](const std::pair<uint32_t, int> &end) {
      return std::pair(at[end.first].dot(along), end.first);
    });
    int open = 0;
    for (size_t i = 0; i + 1 < ends.size(); ++i) {
      open -= ends[i].second;
      const uint32_t a = ends[i].first, b = ends[i + 1].first;
      if (a == b)
        continue;
      for (int k = 0; k < std::abs(open); ++k) {
        rest.edges.push_back(open > 0 ? Segment(a, b) : Segment(b, a));
        segments.push_back(open > 0 ? Segment(b, a) : Segment(a, b));
      }
    }
    if (!rest.edges.empty())
      out.caps.push_back(std::move(rest));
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
  if (!open.empty())
    out.caps.push_back({-normal, slot, std::move(open)});
  return out;
}

// A face that bulges in and out by about `rough`. What that is at a place goes
// by the place alone, and by how far from the rim it is: the piece on the other
// side has the same face with the same rim. The rim is not cut, or what it
// meets there would have to be.
void addRoughFace(Welded &mesh, std::vector<uint32_t> triangles,
                  const std::vector<Segment> &rim, const Vector3f &normal,
                  uint32_t slot, float rough) {
  constexpr int kMostHalvings = 5;
  constexpr size_t kMostTriangles = 4000; // of one face
  if (triangles.empty())
    return;
  std::vector<Vector3f> &at = mesh.points.at;
  mesh.colors.resize(at.size(), PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  const float wanted = rough * 2.5f;
  const auto toRim = [&](const Vector3f &place) {
    float away = PhMeshRebuild::kNowhere;
    for (const auto &[a, b] : rim) {
      const Vector3f side = at[b] - at[a];
      const float t = std::clamp((place - at[a]).dot(side) /
                                     std::max(side.squaredNorm(), 1e-20f),
                                 0.0f, 1.0f);
      away = std::min(away, (at[a] + side * t - place).norm());
    }
    return away;
  };
  // A triangle's side can run along the rim past a point that all but falls
  // together with another: where it is tells, not whether it is the rim's.
  const auto isAlongRim = [&](uint32_t a, uint32_t b) {
    return toRim((at[a] + at[b]) * 0.5f) < rough * 1e-2f;
  };
  for (int i = 0; i < kMostHalvings; ++i) {
    Pairs halves(triangles.size());
    std::vector<uint32_t> finer;
    bool isAny = false;
    const auto half = [&](uint32_t a, uint32_t b) {
      if ((at[a] - at[b]).norm() <= wanted || isAlongRim(a, b))
        return kNone;
      bool added = false;
      uint32_t &point = halves.at(a, b, added);
      if (added) {
        point = static_cast<uint32_t>(at.size());
        at.push_back(Vector3f((at[a] + at[b]) * 0.5f));
        mesh.colors.push_back(mixed(mesh.colors[a], mesh.colors[b], 0.5f));
      }
      return point;
    };
    const auto put = [&](uint32_t a, uint32_t b, uint32_t c) {
      finer.insert(finer.end(), {a, b, c});
    };
    for (size_t t = 0; t + 2 < triangles.size(); t += 3) {
      const std::array<uint32_t, 3> p{triangles[t], triangles[t + 1],
                                      triangles[t + 2]};
      const std::array<uint32_t, 3> m{half(p[0], p[1]), half(p[1], p[2]),
                                      half(p[2], p[0])};
      const auto many = 3 - std::ranges::count(m, kNone);
      isAny |= many > 0;
      // The one side that is another than the two others goes from a to b.
      const size_t k =
          many == 1
              ? static_cast<size_t>(
                    std::ranges::find_if(m, [](auto x) { return x != kNone; }) -
                    m.begin())
              : static_cast<size_t>(std::ranges::find(m, kNone) - m.begin()) %
                    3;
      const uint32_t a = p[k], b = p[(k + 1) % 3], c = p[(k + 2) % 3];
      const uint32_t ab = m[k], bc = m[(k + 1) % 3], ca = m[(k + 2) % 3];
      if (many == 0) {
        put(a, b, c);
      } else if (many == 1) {
        put(a, ab, c);
        put(ab, b, c);
      } else if (many == 2) {
        put(a, b, bc);
        put(a, bc, ca);
        put(ca, bc, c);
      } else {
        put(a, ab, ca);
        put(ab, b, bc);
        put(ca, bc, c);
        put(ab, bc, ca);
      }
    }
    triangles = std::move(finer);
    if (!isAny || triangles.size() > kMostTriangles * 3)
      break;
  }

  const size_t firstVertex = mesh.soup.vertices.size();
  const size_t firstIndex = mesh.soup.indices.size();
  addFace(mesh, triangles, normal, slot);
  // The same way for both that share the face.
  int largest = 0;
  normal.cwiseAbs().maxCoeff(&largest);
  const Vector3f way = normal[largest] < 0.0f ? Vector3f(-normal) : normal;
  std::vector<Vertex> &vertices = mesh.soup.vertices;
  for (size_t v = firstVertex; v < vertices.size(); ++v) {
    Vector3f &place = at[mesh.points.of[v]];
    const float share = std::min(toRim(place) / (rough * 2.0f), 1.0f);
    const Eigen::Vector3d in = place.cast<double>() / (rough * 6.0);
    const double noise =
        PhNoise::smooth(in.x(), in.y(), in.z(), 0.5) +
        0.5 * PhNoise::smooth(in.x() * 2.1, in.y() * 2.1, in.z() * 2.1, 3.5);
    // Those of the rim stay to the last bit.
    if (share > 1e-4f)
      place +=
          way * (rough * share * (2.0f - share) * static_cast<float>(noise));
    vertices[v].position = PhVector3f(place);
  }
  std::vector<Vector3f> normals(vertices.size() - firstVertex,
                                Vector3f::Zero());
  const std::vector<uint32_t> &indices = mesh.soup.indices;
  for (size_t i = firstIndex; i + 2 < indices.size(); i += 3) {
    const Vector3f a = vertices[indices[i]].position.toEigen();
    Vector3f turn = (vertices[indices[i + 1]].position.toEigen() - a)
                        .cross(vertices[indices[i + 2]].position.toEigen() - a);
    if (turn.dot(normal) < 0.0f)
      turn = -turn;
    for (size_t k = 0; k < 3; ++k)
      normals[indices[i + k] - firstVertex] += turn;
  }
  for (size_t v = 0; v < normals.size(); ++v)
    if (normals[v].squaredNorm() > 1e-30f)
      vertices[firstVertex + v].normal =
          PhVector3f(Vector3f(normals[v].normalized()));
}

// Fills what the cuts opened. `left` counts the rims that do not close, since
// the mesh is open there itself.
void closeCaps(Welded &mesh, float winding, int &left, float rough = 0.0f) {
  for (const Cap &cap : mesh.caps) {
    const auto rings = ringsOf(cap.edges, left);
    if (rings.empty())
      continue;
    const Vector3f normal = cap.normal * winding;
    std::vector<uint32_t> triangles;
    if (rings.size() == 1 && rings[0].size() > 4)
      triangles = fan(rings[0], mesh.points.at, normal);
    if (triangles.empty())
      triangles = filled(rings, mesh.points.at, normal);
    if (rough > 0.0f)
      addRoughFace(mesh, std::move(triangles), cap.edges, cap.normal, cap.slot,
                   rough);
    else
      addFace(mesh, triangles, cap.normal, cap.slot);
  }
  mesh.caps.clear();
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
  Welded rest = welded(soupOf(*mesh));
  const float winding = windingOf(rest.soup);
  int open = 0;
  if (cutsLow)
    rest = clipped(rest, way, slab.from, close, slot);
  if (cutsHigh)
    rest = clipped(rest, -way, -slab.to, close, slot);
  closeCaps(rest, winding, open);
  const Soup &soup = rest.soup;
  if (left)
    *left = open;
  if (soup.indices.empty())
    return std::make_shared<PhMesh3d>();
  return meshOf(soup.vertices, soup.indices, soup.ranges);
}

namespace {

// Each part of it that hangs together by itself.
void takeApart(const Welded &mesh, std::vector<Mesh> &parts) {
  const Soup &soup = mesh.soup;
  const Points &points = mesh.points;
  std::vector<uint32_t> root(points.at.size());
  for (uint32_t i = 0; i < root.size(); ++i)
    root[i] = i;
  const auto rootOf = [&](uint32_t point) {
    while (root[point] != point)
      point = root[point] = root[root[point]];
    return point;
  };
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3)
    for (int k = 1; k < 3; ++k)
      root[rootOf(points.of[soup.indices[i + k]])] =
          rootOf(points.of[soup.indices[i]]);
  std::vector<uint32_t> partOf(points.at.size(), kNone);
  uint32_t count = 0;
  for (const uint32_t index : soup.indices)
    if (uint32_t &part = partOf[rootOf(points.of[index])]; part == kNone)
      part = count++;
  if (count == 1) {
    parts.push_back(meshOf(soup.vertices, soup.indices, soup.ranges));
    return;
  }
  std::vector<Soup> each(count);
  std::vector<uint32_t> moved(soup.vertices.size(), kNone);
  for (size_t v = 0; v < soup.vertices.size(); ++v)
    if (const uint32_t part = partOf[rootOf(points.of[v])]; part != kNone) {
      moved[v] = static_cast<uint32_t>(each[part].vertices.size());
      each[part].vertices.push_back(soup.vertices[v]);
    }
  for (const auto &range : soup.ranges) {
    std::vector<uint32_t> before;
    for (const Soup &part : each)
      before.push_back(static_cast<uint32_t>(part.indices.size()));
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         ++i) {
      const uint32_t v = soup.indices[i];
      each[partOf[rootOf(points.of[v])]].indices.push_back(moved[v]);
    }
    for (uint32_t p = 0; p < count; ++p)
      if (const auto now = static_cast<uint32_t>(each[p].indices.size());
          now > before[p])
        each[p].ranges.push_back(
            {before[p], now - before[p], 0, range.materialSlotIndex});
  }
  for (const Soup &part : each)
    parts.push_back(meshOf(part.vertices, part.indices, part.ranges));
}

struct Plane {
  Vector3f normal; // what it points to stays
  float offset = 0.0f;
};
// Whether something is beyond it.
bool takes(const Plane &plane, const Points &points) {
  const float near = nearOf(points, plane.offset);
  return std::ranges::any_of(points.at, [&](const Vector3f &at) {
    return at.dot(plane.normal) - plane.offset < -near;
  });
}

// What is nearer to one seed than to any other.
struct Cell {
  size_t seed = 0;
  std::vector<Plane> planes;
  Eigen::AlignedBox3f box;
};

// Of a box about everything, which is soon cut.
Cell cellOf(const Welded &about, std::span<const PhVector3f> seeds, size_t i,
            float gap) {
  Cell cell{.seed = i, .planes = {}, .box = {}};
  const Vector3f seed = seeds[i].toEigen();
  std::vector<std::pair<float, uint32_t>> others;
  for (size_t j = 0; j < seeds.size(); ++j)
    if (j != i)
      others.emplace_back((seeds[j].toEigen() - seed).norm(),
                          static_cast<uint32_t>(j));
  // The near ones first: those after them have nothing to take any more.
  std::ranges::sort(others);
  Welded rest = about;
  for (const auto &[apart, j] : others) {
    float reach = 0.0f;
    for (const Vector3f &at : rest.points.at)
      reach = std::max(reach, (at - seed).norm());
    const float side = (apart - gap) * 0.5f;
    if (side >= reach)
      break;
    if (apart < 1e-6f) {
      // Of two in one place the first has it all.
      if (j < i)
        return cell;
      continue;
    }
    const Vector3f way = (seeds[j].toEigen() - seed) / apart;
    const Plane plane{-way, -(way.dot(seed) + side)};
    if (!takes(plane, rest.points))
      continue;
    rest = clipped(rest, plane.normal, plane.offset, true, 0);
    cell.planes.push_back(plane);
    if (rest.isEmpty())
      return cell;
  }
  for (const Vector3f &at : rest.points.at)
    cell.box.extend(at);
  return cell;
}

// Of one that is given by its planes.
Cell cellOf(const Welded &about, const PhBreakCells &cells, size_t i,
            float gap) {
  Cell cell{.seed = i, .planes = {}, .box = {}};
  Welded rest = about;
  for (const auto &[normal, offset] : cells.cells[i]) {
    const Plane plane{normal.toEigen(), offset + gap * 0.5f};
    if (!takes(plane, rest.points))
      continue;
    rest = clipped(rest, plane.normal, plane.offset, true, 0);
    cell.planes.push_back(plane);
    if (rest.isEmpty())
      return cell;
  }
  for (const Vector3f &at : rest.points.at)
    cell.box.extend(at);
  return cell;
}

struct Breaking {
  uint32_t slot = 0;
  float rough = 0.0f;
  float winding = 1.0f;
  float margin = 0.0f;
  std::vector<std::vector<Mesh>> pieces; // by seed
  std::atomic<int> left{0};
};

// Halves the cells, and the mesh with them, down to one: each cut goes over
// little more than what is there.
void breakUp(const Welded &mesh, std::span<Cell> cells, int threads,
             Breaking &to) {
  if (mesh.isEmpty() || cells.empty())
    return;
  if (cells.size() == 1) {
    Welded rest;
    const Welded *piece = &mesh;
    for (const Plane &plane : cells[0].planes)
      if (takes(plane, piece->points)) {
        rest = clipped(*piece, plane.normal, plane.offset, true, to.slot);
        piece = &rest;
      }
    if (piece != &rest)
      rest = mesh;
    int left = 0;
    closeCaps(rest, to.winding, left, to.rough);
    to.left += left;
    if (!rest.soup.indices.empty())
      takeApart(rest, to.pieces[cells[0].seed]);
    return;
  }
  Eigen::AlignedBox3f middles;
  for (const Cell &cell : cells)
    middles.extend(cell.box.center());
  int axis = 0;
  middles.sizes().maxCoeff(&axis);
  std::ranges::sort(cells, {}, [&](const Cell &cell) {
    return std::pair(cell.box.center()[axis], cell.seed);
  });
  const auto half = [&](std::span<Cell> those, int own) {
    float low = kNowhere, high = -kNowhere;
    for (const Cell &cell : those) {
      low = std::min(low, cell.box.min()[axis] - to.margin);
      high = std::max(high, cell.box.max()[axis] + to.margin);
    }
    // None of these openings is left in the end.
    Welded rest;
    const Welded *part = &mesh;
    for (const Plane &plane : {Plane{Vector3f::Unit(axis), low},
                               Plane{-Vector3f::Unit(axis), -high}})
      if (takes(plane, part->points)) {
        rest = clipped(*part, plane.normal, plane.offset, true, to.slot);
        part = &rest;
      }
    breakUp(*part, those, own, to);
  };
  const auto low = cells.first(cells.size() / 2),
             high = cells.subspan(cells.size() / 2);
  if (threads < 2) {
    half(low, 1);
    half(high, 1);
    return;
  }
  std::jthread other([&] { half(low, threads / 2); });
  half(high, threads - threads / 2);
}

} // namespace

std::vector<Mesh> fracture(const Mesh &mesh, std::span<const PhVector3f> seeds,
                           Break &how) {
  return fracture(mesh, PhBreakCells{.seeds = {seeds.begin(), seeds.end()}},
                  how);
}

std::vector<Mesh> fracture(const Mesh &mesh, const PhBreakCells &given,
                           Break &how) {
  how.left = 0;
  if (!isSurface(mesh))
    return {};
  if (given.isNothing())
    return {mesh};
  const Welded whole = welded(soupOf(*mesh));
  Eigen::AlignedBox3f box;
  for (const Vector3f &at : whole.points.at)
    box.extend(at);
  const float size = std::max(box.diagonal().norm(), 1e-6f);
  const Vector3f sides = box.sizes() + Vector3f::Constant(size * 0.02f);
  Welded about = welded(soupOf(
      *PhPrimitiveMesh3d::makeBoxGeometry(sides.x(), sides.y(), sides.z())));
  for (Vector3f &at : about.points.at)
    at += box.center();
  for (size_t v = 0; v < about.soup.vertices.size(); ++v)
    about.soup.vertices[v].position =
        PhVector3f(about.points.at[about.points.of[v]]);
  const int threads = std::max(how.threads, 1);
  // The cells are found where along the grain is as near as across it.
  std::vector<PhVector3f> seeds = given.seeds;
  const bool isLonger = given.longer > 1.0f && !seeds.empty();
  Eigen::Matrix3f shorten = Eigen::Matrix3f::Identity();
  Welded shorter;
  if (isLonger) {
    const Vector3f grain = given.grain.toEigen().normalized();
    shorten += grain * grain.transpose() * (1.0f / given.longer - 1.0f);
    for (PhVector3f &seed : seeds)
      seed = PhVector3f(Vector3f(shorten * seed.toEigen()));
    shorter = about;
    for (Vector3f &at : shorter.points.at)
      at = shorten * at;
    for (size_t v = 0; v < shorter.soup.vertices.size(); ++v)
      shorter.soup.vertices[v].position =
          PhVector3f(shorter.points.at[shorter.points.of[v]]);
  }
  const auto found = [&](size_t i) {
    if (seeds.empty())
      return cellOf(about, given, i, how.gap);
    if (!isLonger)
      return cellOf(about, seeds, i, how.gap);
    Cell cell = cellOf(shorter, seeds, i, 0.0f);
    for (Plane &plane : cell.planes) {
      const Vector3f normal = shorten * plane.normal;
      const float length = normal.norm();
      plane = {normal / length, plane.offset / length + how.gap * 0.5f};
    }
    if (!cell.box.isEmpty())
      cell.box.transform(Eigen::Affine3f(shorten.inverse()));
    return cell;
  };
  const size_t many = seeds.empty() ? given.cells.size() : seeds.size();
  std::vector<Cell> cells(many);
  {
    std::atomic<size_t> next{0};
    const auto work = [&] {
      for (size_t i = next++; i < cells.size(); i = next++)
        cells[i] = found(i);
    };
    std::vector<std::jthread> others;
    for (int i = 1; i < std::min(threads, static_cast<int>(cells.size())); ++i)
      others.emplace_back(work);
    work();
  }
  std::erase_if(cells, [](const Cell &cell) { return cell.box.isEmpty(); });

  Breaking to;
  to.slot = how.slot;
  to.rough = how.rough;
  to.winding = windingOf(whole.soup);
  to.margin = size * 1e-4f;
  to.pieces.resize(many);
  breakUp(whole, cells, threads, to);
  how.left = to.left;
  std::vector<Mesh> pieces;
  for (auto &of : to.pieces)
    std::ranges::move(of, std::back_inserter(pieces));
  return pieces;
}

std::vector<PhVector3f> scatter(const Mesh &mesh, int count, uint32_t seed) {
  std::vector<PhVector3f> places;
  if (!isSurface(mesh) || count <= 0)
    return places;
  const Soup soup = soupOf(*mesh);
  const auto corner = [&](size_t index) {
    return soup.vertices[soup.indices[index]].position.toEigen();
  };
  std::vector<double> upTo;
  double area = 0.0;
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const Vector3f a = corner(i);
    area += (corner(i + 1) - a).cross(corner(i + 2) - a).norm();
    upTo.push_back(area);
  }
  if (!(area > 0.0))
    return places;
  // What <random> gives is not the same everywhere.
  uint64_t state = mixed(uint64_t(seed) + 0x9e3779b97f4a7c15ull);
  const auto draw = [&] {
    state += 0x9e3779b97f4a7c15ull;
    return double(mixed(state) >> 11) * 0x1p-53;
  };
  const auto onIt = [&] {
    const auto found = std::ranges::upper_bound(upTo, draw() * area);
    const size_t i = size_t(std::min<ptrdiff_t>(found - upTo.begin(),
                                                ptrdiff_t(upTo.size()) - 1)) *
                     3;
    float u = float(draw()), v = float(draw());
    if (u + v > 1.0f) {
      u = 1.0f - u;
      v = 1.0f - v;
    }
    const Vector3f a = corner(i);
    return Vector3f(a + (corner(i + 1) - a) * u + (corner(i + 2) - a) * v);
  };
  for (int i = 0; i < count; ++i) {
    // Between two of its places it is mostly in it.
    const Vector3f from = onIt(), to = onIt();
    places.emplace_back(Vector3f(from + (to - from) * float(draw())));
  }
  return places;
}

Mesh extrude(const Mesh &mesh, const Push &push, int *count) {
  if (count)
    *count = 0;
  if (!isSurface(mesh))
    return mesh;
  Soup soup = soupOf(*mesh);
  const Points points = pointsOf(soup.vertices);
  dropEmpty(soup, points);
  const Edges edges = edgesOf(soup.indices, points.of);
  const float winding = windingOf(soup);
  const size_t triangles = soup.indices.size() / 3;
  const auto pointAt = [&](size_t corner) {
    return points.of[soup.indices[corner]];
  };
  // As long as the triangle is large.
  std::vector<Vector3f> normals(triangles);
  for (size_t t = 0; t < triangles; ++t) {
    const Vector3f a = points.at[pointAt(t * 3)];
    normals[t] = (points.at[pointAt(t * 3 + 1)] - a)
                     .cross(points.at[pointAt(t * 3 + 2)] - a) *
                 winding;
  }

  // Which go together.
  std::vector<uint32_t> face(triangles);
  for (uint32_t t = 0; t < triangles; ++t)
    face[t] = t;
  const auto faceOf = [&](uint32_t t) {
    while (face[t] != t)
      t = face[t] = face[face[t]];
    return t;
  };
  if (push.within >= 0.0f) {
    const float most =
        std::min(push.within, 180.0f) * std::numbers::pi_v<float> / 180.0f;
    for (const Edge &edge : edges.all) {
      if (edge.faces != 2 || edge.a == edge.b)
        continue;
      const uint32_t a = edge.corners[0] / 3, b = edge.corners[1] / 3;
      const float bend = std::atan2(normals[a].cross(normals[b]).norm(),
                                    normals[a].dot(normals[b]));
      if (bend <= most + 1e-4f)
        face[faceOf(a)] = faceOf(b);
    }
  }

  // By the first triangle of each: what it is made of, and how far it goes.
  struct Face {
    Vector3f middle = Vector3f::Zero();
    double area = 0.0, much = 0.0;
    float distance = 0.0f;
    bool goes = false;
  };
  std::vector<Face> faces(triangles);
  const bool isWeighed = push.much.size() == soup.vertices.size();
  for (uint32_t t = 0; t < triangles; ++t) {
    Face &of = faces[faceOf(t)];
    const float area = normals[t].norm();
    for (size_t k = 0; k < 3; ++k) {
      of.middle += points.at[pointAt(t * 3 + k)] * (area / 3.0f);
      of.much += isWeighed
                     ? double(push.much[soup.indices[t * 3 + k]]) * area / 3.0
                     : area / 3.0;
    }
    of.area += area;
  }
  int gone = 0;
  uint32_t number = 0;
  std::vector<bool> isKnown(triangles);
  for (uint32_t t = 0; t < triangles; ++t) {
    const uint32_t f = faceOf(t);
    if (isKnown[f])
      continue;
    isKnown[f] = true;
    // By the order they come in, whichever triangle stands for each.
    const auto draw = [&](uint64_t what) {
      const uint64_t bits =
          mixed(mixed((uint64_t(push.seed) << 32 | number) + 1) + what);
      return float(double(bits >> 11) * 0x1p-53);
    };
    ++number;
    Face &of = faces[f];
    if (!(of.area > 0.0) || draw(1) >= push.share)
      continue;
    of.middle /= static_cast<float>(of.area);
    of.much /= of.area;
    of.distance =
        push.distance * float(of.much) * (1.0f - push.spread * draw(2));
    of.goes = of.much > 0.0 && (of.distance != 0.0f || push.inset != 0.0f);
    gone += of.goes ? 1 : 0;
  }
  if (count)
    *count = gone;
  if (gone == 0)
    return mesh;

  // Its points by themselves, out along the way the face is there.
  Pairs held(soup.indices.size());
  std::vector<Vector3f> out;
  std::vector<std::pair<uint32_t, uint32_t>> ofOut; // face and point
  std::vector<uint32_t> outOf(soup.indices.size(), kNone);
  const auto offset = static_cast<uint32_t>(points.at.size());
  for (uint32_t t = 0; t < triangles; ++t) {
    const uint32_t f = faceOf(t);
    if (!faces[f].goes)
      continue;
    for (size_t k = 0; k < 3; ++k) {
      bool added = false;
      // Numbers of points and of faces do not meet, so the pair has an order.
      uint32_t &point = held.at(pointAt(t * 3 + k), offset + f, added);
      if (added) {
        point = static_cast<uint32_t>(out.size());
        out.push_back(Vector3f::Zero());
        ofOut.emplace_back(f, pointAt(t * 3 + k));
      }
      out[point] += normals[t];
      outOf[t * 3 + k] = point;
    }
  }
  for (size_t p = 0; p < out.size(); ++p) {
    const Face &of = faces[ofOut[p].first];
    const Vector3f from = points.at[ofOut[p].second];
    const Vector3f way = out[p].squaredNorm() > 1e-30f
                             ? Vector3f(out[p].normalized())
                             : Vector3f(Vector3f::Zero());
    const float inset = push.inset * float(of.much);
    out[p] = from + (of.middle - from) * inset + way * of.distance;
  }

  // The sides first: they are where the corners were.
  std::vector<uint32_t> sides;
  std::vector<Vertex> &vertices = soup.vertices;
  for (size_t corner = 0; corner < soup.indices.size(); ++corner) {
    const auto t = static_cast<uint32_t>(corner / 3);
    if (outOf[corner] == kNone)
      continue;
    const Edge &edge = edges.all[edges.from[corner]];
    if (edge.a == edge.b ||
        (edge.faces == 2 &&
         faceOf(edge.corners[0] / 3) == faceOf(edge.corners[1] / 3)))
      continue;
    const size_t next = corner % 3 == 2 ? corner - 2 : corner + 1;
    const Vector3f a = points.at[pointAt(corner)], b = points.at[pointAt(next)],
                   up = out[outOf[corner]], upNext = out[outOf[next]];
    // Of both halves, since one may be nothing where it goes to a point.
    const Vector3f cross =
        ((b - a).cross(upNext - a) + (upNext - a).cross(up - a)) * winding;
    const PhVector3f normal(cross.squaredNorm() > 1e-30f
                                ? Vector3f(cross.normalized())
                                : Vector3f(normals[t].normalized()));
    const float length = (b - a).norm();
    const auto first = static_cast<uint32_t>(vertices.size());
    const PhColor colorA = vertices[soup.indices[corner]].color,
                  colorB = vertices[soup.indices[next]].color;
    vertices.push_back({PhVector3f(a), normal, colorA, PhVector2f(0.0f, 0.0f)});
    vertices.push_back(
        {PhVector3f(b), normal, colorB, PhVector2f(length, 0.0f)});
    vertices.push_back({PhVector3f(upNext), normal, colorB,
                        PhVector2f(length, -(upNext - b).norm())});
    vertices.push_back(
        {PhVector3f(up), normal, colorA, PhVector2f(0.0f, -(up - a).norm())});
    sides.insert(sides.end(),
                 {first, first + 1, first + 2, first, first + 2, first + 3});
  }
  // Then the faces themselves, on vertices no other has.
  Pairs moved(soup.indices.size());
  const auto many = static_cast<uint32_t>(vertices.size());
  for (size_t corner = 0; corner < soup.indices.size(); ++corner) {
    if (outOf[corner] == kNone)
      continue;
    bool added = false;
    uint32_t &index =
        moved.at(soup.indices[corner],
                 many + faceOf(static_cast<uint32_t>(corner / 3)), added);
    if (added) {
      index = static_cast<uint32_t>(vertices.size());
      Vertex vertex = vertices[soup.indices[corner]];
      vertex.position = PhVector3f(out[outOf[corner]]);
      vertices.push_back(vertex);
    }
    soup.indices[corner] = index;
  }
  if (!sides.empty()) {
    soup.ranges.push_back({static_cast<uint32_t>(soup.indices.size()),
                           static_cast<uint32_t>(sides.size()), 0, push.slot});
    soup.indices.insert(soup.indices.end(), sides.begin(), sides.end());
  }
  return bySlot(meshOf(vertices, soup.indices, soup.ranges));
}

Mesh mirror(const Mesh &mesh, int axis, float at, bool cut, bool below) {
  if (!isSurface(mesh))
    return mesh;
  const Vector3f way = Vector3f::Unit(axis);
  Mesh half = mesh;
  if (cut) {
    Slab slab{.way = PhVector3f(way)};
    (below ? slab.to : slab.from) = at;
    half = PhMeshRebuild::cut(mesh, slab, false, 0);
    if (!half->isValid())
      return half;
  }
  Soup soup = soupOf(*half);
  float most = std::abs(at);
  for (const Vertex &vertex : soup.vertices)
    most = std::max(most, std::abs(vertex.position.toEigen()[axis]));
  const float near = most * 4e-6f;
  const auto isOnPlane = [&](const Vertex &vertex) {
    return std::abs(vertex.position.toEigen()[axis] - at) <= near;
  };
  const auto count = static_cast<uint32_t>(soup.vertices.size());
  for (uint32_t v = 0; v < count; ++v) {
    if (isOnPlane(soup.vertices[v])) {
      Vector3f place = soup.vertices[v].position.toEigen(),
               normal = soup.vertices[v].normal.toEigen();
      place[axis] = at;
      soup.vertices[v].position = PhVector3f(place);
      // Smooth across it, unless it comes to an edge there.
      if (cut && std::abs(normal[axis]) < 0.35f) {
        normal[axis] = 0.0f;
        soup.vertices[v].normal = PhVector3f(Vector3f(normal.normalized()));
      }
    }
    Vertex image = soup.vertices[v];
    Vector3f place = image.position.toEigen(), normal = image.normal.toEigen();
    place[axis] = at * 2.0f - place[axis];
    normal[axis] = -normal[axis];
    image.position = PhVector3f(place);
    image.normal = PhVector3f(normal);
    soup.vertices.push_back(image);
  }
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
  for (const auto &range : soup.ranges) {
    const auto first = static_cast<uint32_t>(indices.size());
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const uint32_t a = soup.indices[i], b = soup.indices[i + 1],
                     c = soup.indices[i + 2];
      // One in the plane would be within.
      if (cut && isOnPlane(soup.vertices[a]) && isOnPlane(soup.vertices[b]) &&
          isOnPlane(soup.vertices[c]))
        continue;
      indices.insert(indices.end(), {a, b, c, a + count, c + count, b + count});
    }
    if (const auto many = static_cast<uint32_t>(indices.size()) - first)
      ranges.push_back({first, many, 0, range.materialSlotIndex});
  }
  if (indices.empty())
    return std::make_shared<PhMesh3d>();
  return meshOf(soup.vertices, indices, ranges);
}

Mesh closeHoles(const Mesh &mesh, int mostEdges, Holes *holes) {
  Holes count;
  if (holes)
    *holes = count;
  if (!isSurface(mesh))
    return mesh;
  Welded whole = welded(soupOf(*mesh));
  Soup &soup = whole.soup;
  Points &points = whole.points;
  const float winding = windingOf(soup);
  const Edges edges = edgesOf(soup.indices, points.of);
  std::vector<Segment> open;
  std::unordered_map<uint32_t, uint32_t> slotAt; // by a point of the edge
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
    addFace(whole, triangles, normal * winding, slotAt[ring.front()]);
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

Mesh bySlot(const Mesh &mesh) {
  if (!isSurface(mesh) || mesh->subMeshes().size() < 2)
    return mesh;
  Soup soup = soupOf(*mesh);
  std::ranges::stable_sort(soup.ranges, {},
                           &PhMesh3d::PhSubMesh3d::materialSlotIndex);
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
  for (const auto &range : soup.ranges) {
    const auto from = soup.indices.begin() + range.firstIndex;
    if (ranges.empty() ||
        ranges.back().materialSlotIndex != range.materialSlotIndex)
      ranges.push_back({static_cast<uint32_t>(indices.size()), 0, 0,
                        range.materialSlotIndex});
    indices.insert(indices.end(), from, from + range.indexCount);
    ranges.back().indexCount += range.indexCount;
  }
  return meshOf(soup.vertices, indices, ranges);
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

void layFace(const Laying &how, std::span<const PhVector3f> at,
             const PhVector3f &normal, std::span<PhVector2f> uv) {
  const auto &[layout, given, fit, repeat, low, high] = how;
  const int axis = std::clamp(given, 0, 2);
  const auto share = [&](float value, int of) {
    const float length = high[of] - low[of];
    return length > 0.0f ? (value - low[of]) / length : 0.5f;
  };
  const size_t count = std::min(at.size(), uv.size());
  if (layout == Layout::Flat || layout == Layout::Box) {
    int from = axis;
    bool back = false;
    if (layout == Layout::Box) {
      normal.toEigen().cwiseAbs().maxCoeff(&from);
      back = normal[from] < 0.0f;
    }
    // Seen from the end of an axis, upright: to the right, and down.
    const int right = from == 0 ? 2 : 0, down = from == 1 ? 2 : 1;
    const bool mirrored = from == 0 ? !back : from == 2 && back;
    const bool upwards = from == 1 ? back : true;
    for (size_t k = 0; k < count; ++k) {
      const PhVector3f &place = at[k];
      float u = mirrored ? -place[right] : place[right],
            v = upwards ? -place[down] : place[down];
      if (fit) {
        u = share(place[right], right);
        v = share(place[down], down);
        u = mirrored ? 1.0f - u : u;
        v = upwards ? 1.0f - v : v;
      }
      uv[k] = PhVector2f(u * repeat.x(), v * repeat.y());
    }
    return;
  }

  const int side = (axis + 1) % 3, other = (axis + 2) % 3;
  constexpr float turn = 2.0f * std::numbers::pi_v<float>;
  const float wide =
      std::max(high[side] - low[side], high[other] - low[other]) * 0.5f;
  const Vector3f middle = (low.toEigen() + high.toEigen()) * 0.5f;
  // All of a picture's edge is in a pole: each face has its part.
  std::vector<char> isPole(count, 0);
  std::optional<float> before;
  float sum = 0.0f;
  int many = 0;
  for (size_t k = 0; k < count; ++k) {
    const Vector3f off = at[k].toEigen() - middle;
    const float radius = std::hypot(off[side], off[other]);
    isPole[k] = radius <= wide * 1e-4f;
    float u = std::atan2(off[other], off[side]) / turn + 0.5f;
    if (!isPole[k]) {
      // Across the seam it goes on.
      if (before)
        u -= std::round(u - *before);
      else
        before = u;
      sum += u;
      ++many;
    }
    uv[k] = PhVector2f(u, layout == Layout::Cylinder
                              ? 1.0f - share(at[k][axis], axis)
                              : std::atan2(radius, off[axis]) / (turn * 0.5f));
  }
  const float scaleU = fit ? 1.0f : turn * wide;
  const float scaleV = fit                          ? 1.0f
                       : layout == Layout::Cylinder ? high[axis] - low[axis]
                                                    : turn * 0.5f * wide;
  for (size_t k = 0; k < count; ++k) {
    const float u = !isPole[k] ? uv[k].x()
                    : many > 0 ? sum / float(many)
                               : 0.5f;
    uv[k] =
        PhVector2f(u * scaleU * repeat.x(), uv[k].y() * scaleV * repeat.y());
  }
}

Mesh layOut(const Mesh &mesh, Layout layout, int axis, bool fit,
            const PhVector2f &repeat) {
  if (!isSurface(mesh))
    return mesh;
  Soup soup = soupOf(*mesh);
  const Laying how{.layout = layout,
                   .axis = axis,
                   .fit = fit,
                   .repeat = repeat,
                   .low = mesh->localBounds().min,
                   .high = mesh->localBounds().max};

  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  indices.reserve(soup.indices.size());
  // One for each place in the picture that a vertex has.
  std::unordered_map<uint64_t, std::vector<uint32_t>> made;
  const auto put = [&](uint32_t v, const PhVector2f &uv) {
    Vertex vertex = soup.vertices[v];
    vertex.texCoord = uv;
    auto &others = made[v];
    for (const uint32_t known : others)
      if (std::abs(vertices[known].texCoord.x() - uv.x()) < 1e-5f &&
          std::abs(vertices[known].texCoord.y() - uv.y()) < 1e-5f)
        return known;
    others.push_back(static_cast<uint32_t>(vertices.size()));
    vertices.push_back(vertex);
    return others.back();
  };

  const float winding = windingOf(soup);
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    std::array<PhVector3f, 3> at;
    for (size_t k = 0; k < 3; ++k)
      at[k] = soup.vertices[soup.indices[i + k]].position;
    const Vector3f normal =
        (at[1] - at[0]).toEigen().cross((at[2] - at[0]).toEigen()) * winding;
    std::array<PhVector2f, 3> uv;
    layFace(how, at, PhVector3f(normal), uv);
    for (size_t k = 0; k < 3; ++k)
      indices.push_back(put(soup.indices[i + k], uv[k]));
  }
  return meshOf(vertices, indices, soup.ranges);
}

} // namespace PhMeshRebuild
