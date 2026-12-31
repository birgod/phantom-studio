#include "core/PhMeshModify.hpp"

#include "core/PhImage.hpp"
#include "core/PhMeshParts.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <unordered_map>
#include <vector>

using namespace PhMeshParts;
using Eigen::Vector3f;

namespace {

// The triangles around each vertex and those that share its place and its
// normal, as one direction: how the surface lies there, apart from what the
// normals say.
class Lie {
public:
  Lie(const Soup &soup, const Points &points) : _soup(soup) {
    struct Key {
      uint32_t point;
      std::array<int, 3> normal;
      bool operator==(const Key &) const = default;
    };
    struct Hash {
      size_t operator()(const Key &key) const {
        return mixed((uint64_t(key.point) << 32) ^
                     mixed((uint64_t(uint32_t(key.normal[0])) << 40) ^
                           (uint64_t(uint32_t(key.normal[1])) << 20) ^
                           uint32_t(key.normal[2])));
      }
    };
    std::unordered_map<Key, uint32_t, Hash> groups;
    groups.reserve(soup.vertices.size());
    _group.resize(soup.vertices.size());
    for (size_t v = 0; v < soup.vertices.size(); ++v) {
      const PhVector3f &normal = soup.vertices[v].normal;
      const Key key{points.of[v],
                    {int(std::lround(normal.x() * 1000.0f)),
                     int(std::lround(normal.y() * 1000.0f)),
                     int(std::lround(normal.z() * 1000.0f))}};
      _group[v] =
          groups.try_emplace(key, uint32_t(groups.size())).first->second;
    }
    _count = groups.size();
  }

  template <typename At> std::vector<Vector3f> of(const At &at) const {
    std::vector<Vector3f> facing(_count, Vector3f::Zero());
    const auto &indices = _soup.indices;
    for (size_t i = 0; i + 2 < indices.size(); i += 3) {
      const Vector3f a = at(indices[i]);
      const Vector3f cross =
          (at(indices[i + 1]) - a).cross(at(indices[i + 2]) - a);
      for (size_t k = 0; k < 3; ++k)
        facing[_group[indices[i + k]]] += cross;
    }
    return facing;
  }
  uint32_t group(size_t vertex) const { return _group[vertex]; }

private:
  const Soup &_soup;
  std::vector<uint32_t> _group;
  size_t _count = 0;
};

// The vertices moved to `to`, their normals turned as the surface is.
PhMeshModify::Mesh turned(const PhMesh3d &mesh, const Soup &soup,
                          const Points &points,
                          const std::vector<Vector3f> &to) {
  const Lie lie(soup, points);
  const auto before =
      lie.of([&](uint32_t v) { return soup.vertices[v].position.toEigen(); });
  const auto after = lie.of([&](uint32_t v) { return to[v]; });
  std::vector<Vertex> out = soup.vertices;
  for (size_t v = 0; v < out.size(); ++v) {
    const Vector3f &from = before[lie.group(v)], &now = after[lie.group(v)];
    out[v].position = PhVector3f(to[v]);
    if (from.squaredNorm() < 1e-30f || now.squaredNorm() < 1e-30f)
      continue;
    const Vector3f normal =
        Eigen::Quaternionf::FromTwoVectors(from, now) * out[v].normal.toEigen();
    if (normal.squaredNorm() > 1e-20f)
      out[v].normal = PhVector3f(Vector3f(normal.normalized()));
  }
  return withVertices(mesh, out);
}

bool isSurface(const PhMeshModify::Mesh &mesh) {
  return mesh && mesh->isValid() &&
         mesh->topology() == PhMesh3d::Topology::Triangles;
}

Vertex between(const Vertex &a, const Vertex &b) {
  Vertex out;
  out.position = PhVector3f(
      Vector3f((a.position.toEigen() + b.position.toEigen()) * 0.5f));
  const Vector3f normal = a.normal.toEigen() + b.normal.toEigen();
  out.normal = normal.squaredNorm() > 1e-20f
                   ? PhVector3f(Vector3f(normal.normalized()))
                   : a.normal;
  out.color =
      PhColor((a.color.r + b.color.r) * 0.5f, (a.color.g + b.color.g) * 0.5f,
              (a.color.b + b.color.b) * 0.5f, (a.color.a + b.color.a) * 0.5f);
  out.texCoord = PhVector2f((a.texCoord.x() + b.texCoord.x()) * 0.5f,
                            (a.texCoord.y() + b.texCoord.y()) * 0.5f);
  return out;
}

// One step of the round scheme, for the points alone.
struct Round {
  std::vector<Vector3f> at;
  // By vertex.
  std::vector<uint32_t> of;
  // Edges that stay as they are drawn, in points.
  std::vector<std::pair<uint32_t, uint32_t>> sharp;
};

void markSharp(Edges &edges,
               const std::vector<std::pair<uint32_t, uint32_t>> &pairs) {
  Pairs sharp(pairs.size() + 16);
  bool added = false;
  for (const auto &[a, b] : pairs)
    sharp.at(a, b, added) = 1;
  for (Edge &edge : edges.all) {
    uint32_t &held = sharp.at(edge.a, edge.b, added);
    if (added)
      held = 0;
    edge.sharp = held != 0;
  }
}

// How much a triangle says about the normal at its corners.
enum class Say {
  ByArea,
  // As wide as the corner is: the two halves of a square are one, not two.
  ByAngle,
};

// Normals anew: smooth, but for across the edges that are sharp.
void drawNormals(Soup &soup, const std::vector<Vector3f> &at,
                 const std::vector<uint32_t> &of, const Edges &edges,
                 float winding, Say say) {
  // Corners that share a normal: those of two triangles, at either end of an
  // edge between them that is not sharp.
  std::vector<uint32_t> group(soup.indices.size());
  std::iota(group.begin(), group.end(), 0u);
  const auto rootOf = [&](uint32_t c) {
    while (group[c] != c)
      c = group[c] = group[group[c]];
    return c;
  };
  const auto nextOf = [](uint32_t c) { return c % 3 == 2 ? c - 2 : c + 1; };
  for (const Edge &edge : edges.all) {
    if (edge.sharp || edge.faces != 2)
      continue;
    const uint32_t one = edge.corners[0], other = edge.corners[1];
    const auto join = [&](uint32_t x, uint32_t y) {
      group[rootOf(x)] = rootOf(y);
    };
    if (of[soup.indices[one]] == of[soup.indices[other]]) {
      join(one, other);
      join(nextOf(one), nextOf(other));
    } else {
      join(one, nextOf(other));
      join(nextOf(one), other);
    }
  }
  std::vector<Vector3f> facing(soup.indices.size(), Vector3f::Zero());
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const std::array<Vector3f, 3> corner = {at[of[soup.indices[i]]],
                                            at[of[soup.indices[i + 1]]],
                                            at[of[soup.indices[i + 2]]]};
    const Vector3f cross =
        (corner[1] - corner[0]).cross(corner[2] - corner[0]) * winding;
    for (uint32_t k = 0; k < 3; ++k) {
      Vector3f &sum = facing[rootOf(static_cast<uint32_t>(i + k))];
      if (say == Say::ByArea) {
        sum += cross;
        continue;
      }
      const Vector3f one = corner[(k + 1) % 3] - corner[k],
                     other = corner[(k + 2) % 3] - corner[k];
      sum += cross.normalized() * std::atan2(cross.norm(), one.dot(other));
    }
  }
  // A vertex for each of the normals it has.
  std::vector<uint32_t> normalOf(soup.vertices.size(), kNone);
  std::unordered_map<uint64_t, uint32_t> more;
  for (size_t c = 0; c < soup.indices.size(); ++c) {
    uint32_t &v = soup.indices[c];
    const uint32_t root = rootOf(static_cast<uint32_t>(c));
    if (normalOf[v] == root)
      continue;
    if (normalOf[v] != kNone) {
      const auto [held, added] = more.try_emplace(
          (uint64_t(v) << 32) | root, uint32_t(soup.vertices.size()));
      if (!added) {
        v = held->second;
        continue;
      }
      soup.vertices.push_back(Vertex(soup.vertices[v]));
      normalOf.push_back(kNone);
      v = held->second;
    }
    normalOf[v] = root;
    if (facing[root].squaredNorm() > 1e-30f)
      soup.vertices[v].normal = PhVector3f(Vector3f(facing[root].normalized()));
  }
}

// A triangle with two corners in one place has no area, and nothing across from
// its third.
void dropSlivers(Soup &soup, const std::vector<uint32_t> &of) {
  std::vector<uint32_t> packed;
  packed.reserve(soup.indices.size());
  for (auto &range : soup.ranges) {
    const auto first = static_cast<uint32_t>(packed.size());
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const uint32_t a = of[soup.indices[i]], b = of[soup.indices[i + 1]],
                     c = of[soup.indices[i + 2]];
      if (a != b && b != c && c != a)
        packed.insert(packed.end(), {soup.indices[i], soup.indices[i + 1],
                                     soup.indices[i + 2]});
    }
    range.firstIndex = first;
    range.indexCount = static_cast<uint32_t>(packed.size()) - first;
  }
  soup.indices = std::move(packed);
}

Vector3f crossOf(const Soup &soup, const Points &points, size_t face) {
  const auto at = [&](size_t k) -> const Vector3f & {
    return points.at[points.of[soup.indices[face * 3 + k]]];
  };
  return (at(1) - at(0)).cross(at(2) - at(0));
}

// Whether the two triangles of an edge face the same side: they go along it in
// opposite ways then.
bool agree(const Soup &soup, const Points &points, const Edge &edge) {
  return points.of[soup.indices[edge.corners[0]]] !=
         points.of[soup.indices[edge.corners[1]]];
}

// The triangles of each part turned to agree with one another, and so that the
// part faces out, or in. How many were turned.
size_t faceOut(Soup &soup, const Points &points, const Edges &edges,
               bool inward) {
  const size_t count = soup.indices.size() / 3;
  std::vector<char> turn(count, 0), seen(count, 0);
  std::vector<size_t> part;
  size_t turned = 0;
  for (size_t start = 0; start < count; ++start) {
    if (seen[start])
      continue;
    seen[start] = 1;
    part.assign(1, start);
    bool isOpen = false;
    for (size_t next = 0; next < part.size(); ++next) {
      const size_t face = part[next];
      for (size_t k = 0; k < 3; ++k) {
        const Edge &edge = edges.all[edges.from[face * 3 + k]];
        isOpen = isOpen || edge.faces == 1;
        if (edge.faces != 2)
          continue;
        const uint32_t one = edge.corners[0], other = edge.corners[1];
        const size_t beside = one / 3 == face ? other / 3 : one / 3;
        if (seen[beside])
          continue;
        seen[beside] = 1;
        turn[beside] = agree(soup, points, edge) ? turn[face] : !turn[face];
        part.push_back(beside);
      }
    }

    // What it holds, seen from its own middle, says which side is out. An open
    // one that holds little is a sheet, and its normals say, or a valley would
    // be turned over: a ball's rind holds 0.2 as it is counted here, half of it
    // as much, and a dish a fifth as deep as it is round 0.07.
    Eigen::Vector3d middle = Eigen::Vector3d::Zero();
    double area = 0.0;
    for (const size_t face : part) {
      const double size = crossOf(soup, points, face).cast<double>().norm();
      for (size_t k = 0; k < 3; ++k)
        middle +=
            points.at[points.of[soup.indices[face * 3 + k]]].cast<double>() *
            (size / 3.0);
      area += size;
    }
    if (!(area > 0.0))
      continue;
    middle /= area;
    double holds = 0.0, agreement = 0.0;
    for (const size_t face : part) {
      const Eigen::Vector3d cross =
          crossOf(soup, points, face).cast<double>() * (turn[face] ? -1 : 1);
      holds += cross.dot(
          points.at[points.of[soup.indices[face * 3]]].cast<double>() - middle);
      for (size_t k = 0; k < 3; ++k)
        agreement += cross.dot(soup.vertices[soup.indices[face * 3 + k]]
                                   .normal.toEigen()
                                   .cast<double>());
    }
    const bool isSheet = isOpen &&
                         std::abs(holds) < 0.1 * std::pow(area, 1.5) &&
                         std::abs(agreement) > 0.1 * area;
    const bool isIn = isSheet ? agreement < 0.0 : (holds < 0.0) != inward;
    for (const size_t face : part)
      if ((turn[face] != 0) != isIn) {
        std::swap(soup.indices[face * 3 + 1], soup.indices[face * 3 + 2]);
        ++turned;
      }
  }
  return turned;
}

} // namespace

namespace PhMeshModify {

Mesh subdivide(const Mesh &mesh, int levels, bool round, float creaseDegrees,
               size_t mostTriangles, int *reached) {
  if (reached)
    *reached = 0;
  if (!isSurface(mesh) || levels <= 0)
    return mesh;
  Soup soup = soupOf(*mesh);
  Points points = pointsOf(soup.vertices);
  dropSlivers(soup, points.of);
  if (soup.indices.empty())
    return mesh;
  const float winding = windingOf(soup);
  Round state{.at = std::move(points.at), .of = std::move(points.of)};

  int done = 0;
  for (; done < levels && soup.indices.size() / 3 * 4 <= mostTriangles;
       ++done) {
    Edges edges = edgesOf(soup.indices, state.of);
    if (round) {
      if (done == 0) {
        const float least =
            std::cos(creaseDegrees * std::numbers::pi_v<float> / 180.0f);
        const auto facing = [&](uint32_t corner) {
          const uint32_t i = corner - corner % 3;
          const Vector3f &a = state.at[state.of[soup.indices[i]]];
          return Vector3f(
              (state.at[state.of[soup.indices[i + 1]]] - a)
                  .cross(state.at[state.of[soup.indices[i + 2]]] - a)
                  .normalized());
        };
        for (Edge &edge : edges.all)
          edge.sharp =
              edge.faces != 2 ||
              (creaseDegrees < 180.0f &&
               facing(edge.corners[0]).dot(facing(edge.corners[1])) < least);
      } else {
        markSharp(edges, state.sharp);
      }
    }

    // The points: those there were, then one for each edge.
    const size_t had = state.at.size();
    std::vector<Vector3f> at(had + edges.all.size());
    if (round) {
      struct Around {
        Vector3f all = Vector3f::Zero(), sharp = Vector3f::Zero();
        uint32_t edges = 0, sharpEdges = 0;
      };
      std::vector<Around> around(had);
      for (const Edge &edge : edges.all)
        for (const auto &[here, there] :
             {std::pair(edge.a, edge.b), std::pair(edge.b, edge.a)}) {
          around[here].all += state.at[there];
          ++around[here].edges;
          if (edge.sharp) {
            around[here].sharp += state.at[there];
            ++around[here].sharpEdges;
          }
        }
      for (size_t p = 0; p < had; ++p) {
        const Around &a = around[p];
        if (a.edges == 0 || a.sharpEdges > 2)
          at[p] = state.at[p];
        else if (a.sharpEdges == 2)
          at[p] = state.at[p] * 0.75f + a.sharp * 0.125f;
        else {
          const float n = static_cast<float>(a.edges);
          const float turn =
              0.375f + 0.25f * std::cos(2.0f * std::numbers::pi_v<float> / n);
          const float share = (0.625f - turn * turn) / n;
          at[p] = state.at[p] * (1.0f - n * share) + a.all * share;
        }
      }
    } else {
      std::ranges::copy(state.at, at.begin());
    }
    std::vector<std::pair<uint32_t, uint32_t>> sharp;
    for (size_t e = 0; e < edges.all.size(); ++e) {
      const Edge &edge = edges.all[e];
      const Vector3f ends = state.at[edge.a] + state.at[edge.b];
      const auto middle = static_cast<uint32_t>(had + e);
      at[middle] = !round || edge.sharp
                       ? Vector3f(ends * 0.5f)
                       : Vector3f(ends * 0.375f + (state.at[edge.across[0]] +
                                                   state.at[edge.across[1]]) *
                                                      0.125f);
      if (edge.sharp) {
        sharp.emplace_back(edge.a, middle);
        sharp.emplace_back(middle, edge.b);
      }
    }

    // The vertices: a seam has one on either side.
    Pairs middles(soup.indices.size() / 2 + 16);
    std::vector<uint32_t> indices(soup.indices.size() * 4);
    for (size_t i = 0; i < soup.indices.size(); i += 3) {
      std::array<uint32_t, 3> corner, middle;
      for (size_t k = 0; k < 3; ++k) {
        corner[k] = soup.indices[i + k];
        const uint32_t to = soup.indices[i + (k + 1) % 3];
        bool added = false;
        uint32_t &held = middles.at(corner[k], to, added);
        if (added) {
          held = static_cast<uint32_t>(soup.vertices.size());
          soup.vertices.push_back(
              between(soup.vertices[corner[k]], soup.vertices[to]));
          state.of.push_back(static_cast<uint32_t>(had + edges.from[i + k]));
        }
        middle[k] = held;
      }
      const std::array<uint32_t, 12> four = {
          corner[0], middle[0], middle[2], middle[0], corner[1], middle[1],
          middle[2], middle[1], corner[2], middle[0], middle[1], middle[2]};
      std::ranges::copy(four, indices.begin() + i * 4);
    }
    soup.indices = std::move(indices);
    for (auto &range : soup.ranges) {
      range.firstIndex *= 4;
      range.indexCount *= 4;
    }
    state.at = std::move(at);
    state.sharp = std::move(sharp);
  }
  if (reached)
    *reached = done;
  if (done == 0)
    return mesh;
  if (round) {
    for (size_t v = 0; v < soup.vertices.size(); ++v)
      soup.vertices[v].position = PhVector3f(state.at[state.of[v]]);
    Edges edges = edgesOf(soup.indices, state.of);
    markSharp(edges, state.sharp);
    drawNormals(soup, state.at, state.of, edges, winding, Say::ByArea);
  }
  return meshOf(soup.vertices, soup.indices, soup.ranges);
}

Mesh shade(const Mesh &mesh, float creaseDegrees, Facing facing,
           Shading *shading) {
  if (shading)
    *shading = {};
  if (!isSurface(mesh))
    return mesh;
  Soup soup = soupOf(*mesh);
  const Points points = pointsOf(soup.vertices);
  dropSlivers(soup, points.of);
  if (soup.indices.empty())
    return mesh;
  Edges edges = edgesOf(soup.indices, points.of);
  float winding = 1.0f;
  if (facing == Facing::Keep) {
    winding = windingOf(soup);
  } else {
    const size_t turned =
        faceOut(soup, points, edges, facing == Facing::Inward);
    if (shading)
      shading->turned = turned;
    if (turned > 0)
      edges = edgesOf(soup.indices, points.of);
  }

  // A bend of nothing but rounding is none.
  const float least = std::cos(std::clamp(creaseDegrees, 0.0f, 180.0f) *
                               std::numbers::pi_v<float> / 180.0f) -
                      1e-6f;
  std::vector<Vector3f> faces(soup.indices.size() / 3);
  for (size_t f = 0; f < faces.size(); ++f)
    faces[f] = crossOf(soup, points, f).normalized();
  for (Edge &edge : edges.all) {
    if (edge.faces != 2) {
      edge.sharp = true;
      continue;
    }
    const Vector3f &one = faces[edge.corners[0] / 3],
                   &other = faces[edge.corners[1] / 3];
    // One with no area bends nowhere.
    edge.sharp = !one.isZero() && !other.isZero() && one.dot(other) < least;
    if (!shading)
      continue;
    if (!agree(soup, points, edge))
      ++shading->torn;
    else if (edge.sharp)
      ++shading->hard;
  }
  drawNormals(soup, points.at, points.of, edges, winding, Say::ByAngle);
  return meshOf(soup.vertices, soup.indices, soup.ranges);
}

Mesh smooth(const Mesh &mesh, int times, float strength, bool keepVolume) {
  if (!isSurface(mesh) || times <= 0 || strength <= 0.0f)
    return mesh;
  const Soup soup = soupOf(*mesh);
  Points points = pointsOf(soup.vertices);
  const Edges edges = edgesOf(soup.indices, points.of);
  std::vector<uint32_t> joined(points.at.size(), 0);
  std::vector<char> held(points.at.size(), 0);
  for (const Edge &edge : edges.all) {
    if (edge.a == edge.b)
      continue;
    ++joined[edge.a];
    ++joined[edge.b];
    if (edge.faces == 1)
      held[edge.a] = held[edge.b] = 1;
  }
  std::vector<Vector3f> sum(points.at.size());
  const auto step = [&](float by) {
    std::ranges::fill(sum, Vector3f::Zero());
    for (const Edge &edge : edges.all) {
      if (edge.a == edge.b)
        continue;
      sum[edge.a] += points.at[edge.b];
      sum[edge.b] += points.at[edge.a];
    }
    for (size_t p = 0; p < sum.size(); ++p)
      if (!held[p] && joined[p] > 0)
        points.at[p] +=
            (sum[p] / static_cast<float>(joined[p]) - points.at[p]) * by;
  };
  // Taubin: a step in and a slightly longer one out, which gives back what the
  // large shapes lost and not what the small ones did.
  const float in = std::min(strength, 1.0f) * 0.63f;
  const float out = 1.0f / (0.1f - 1.0f / in);
  for (int i = 0; i < times; ++i) {
    step(in);
    if (keepVolume)
      step(out);
  }
  std::vector<Vector3f> to(soup.vertices.size());
  for (size_t v = 0; v < to.size(); ++v)
    to[v] = points.at[points.of[v]];
  return turned(*mesh, soup, points, to);
}

Mesh move(const Mesh &mesh,
          const std::function<PhVector3f(const PhVector3f &)> &to) {
  if (!mesh || !mesh->isValid())
    return mesh;
  if (mesh->topology() == PhMesh3d::Topology::Lines) {
    const auto held = mesh->vertices();
    std::vector<Vertex> out(held.begin(), held.end());
    for (Vertex &vertex : out)
      vertex.position = to(vertex.position);
    return withVertices(*mesh, out);
  }
  const Soup soup = soupOf(*mesh);
  std::vector<Vector3f> moved(soup.vertices.size());
  for (size_t v = 0; v < moved.size(); ++v)
    moved[v] = to(soup.vertices[v].position).toEigen();
  return turned(*mesh, soup, pointsOf(soup.vertices), moved);
}

std::function<PhVector3f(const PhVector3f &)> deforming(const Deform &how,
                                                        const PhAABB &bounds) {
  constexpr float radians = std::numbers::pi_v<float> / 180.0f;
  const int along = std::clamp(how.axis, 0, 2);
  // The other two, so that a turn about the axis is the same way for each.
  const int side = (along + 1) % 3, other = (along + 2) % 3;
  const float low = bounds.min[along];
  const float height = bounds.max[along] - low;
  if (!(height > 0.0f))
    return {};
  const float start = low + height * std::min(how.from, how.to);
  const float length = std::max(height * std::abs(how.to - how.from), 1e-6f);
  const float angle = how.angle * radians;
  switch (how.kind) {
  case DeformKind::Twist:
    return [=](const PhVector3f &at) {
      const float turn =
          angle * std::clamp((at[along] - start) / length, 0.0f, 1.0f);
      const float c = std::cos(turn), s = std::sin(turn);
      PhVector3f out = at;
      out[side] = at[side] * c - at[other] * s;
      out[other] = at[side] * s + at[other] * c;
      return out;
    };
  case DeformKind::Taper:
    return [=, width = how.width](const PhVector3f &at) {
      const float much = std::lerp(
          1.0f, width, std::clamp((at[along] - start) / length, 0.0f, 1.0f));
      PhVector3f out = at;
      out[side] *= much;
      out[other] *= much;
      return out;
    };
  case DeformKind::Bend:
    break;
  }
  if (std::abs(angle) < 1e-5f)
    return [](const PhVector3f &at) { return at; };
  // The axis goes round a circle this large, straight before and after.
  const float circle = length / angle;
  const float c = std::cos(how.direction * radians),
              s = std::sin(how.direction * radians);
  return [=](const PhVector3f &at) {
    const float towards = at[side] * c + at[other] * s;
    const float across = at[other] * c - at[side] * s;
    const float up = at[along] - start;
    const float within = std::clamp(up, 0.0f, length);
    const float turn = within / circle;
    const float rest = up - within;
    const float from = circle - towards;
    const float bent = circle - from * std::cos(turn) + rest * std::sin(turn);
    PhVector3f out;
    out[along] = start + from * std::sin(turn) + rest * std::cos(turn);
    out[side] = bent * c - across * s;
    out[other] = bent * s + across * c;
    return out;
  };
}

Mesh displace(const Mesh &mesh,
              const std::function<float(const Vertex &)> &height) {
  if (!isSurface(mesh))
    return mesh;
  const Soup soup = soupOf(*mesh);
  const Points points = pointsOf(soup.vertices);
  // Where a hard edge has several normals, the way between them, each counted
  // once however many vertices have it.
  std::vector<Vector3f> way(points.at.size(), Vector3f::Zero());
  std::vector<float> far(points.at.size(), 0.0f);
  std::vector<uint32_t> count(points.at.size(), 0);
  std::vector<std::vector<Vector3f>> several(points.at.size());
  for (size_t v = 0; v < soup.vertices.size(); ++v) {
    const uint32_t p = points.of[v];
    far[p] += height(soup.vertices[v]);
    ++count[p];
    const Vector3f normal = soup.vertices[v].normal.toEigen();
    if (std::ranges::none_of(several[p], [&](const Vector3f &other) {
          return other.dot(normal) > 0.999f;
        })) {
      several[p].push_back(normal);
      way[p] += normal;
    }
  }
  std::vector<Vector3f> to(soup.vertices.size());
  for (size_t v = 0; v < to.size(); ++v) {
    const uint32_t p = points.of[v];
    const float length = way[p].norm();
    to[v] = points.at[p];
    if (length > 1e-6f)
      to[v] += way[p] * (far[p] / static_cast<float>(count[p]) / length);
  }
  return turned(*mesh, soup, points, to);
}

std::vector<Vertex> verticesOf(const PhMesh3d &mesh) {
  if (mesh.topology() == PhMesh3d::Topology::Lines) {
    const auto held = mesh.vertices();
    return {held.begin(), held.end()};
  }
  return soupOf(mesh).vertices;
}

Mesh partWay(const Mesh &from, const Mesh &to, std::span<const float> shares) {
  if (!from || !to || from->topology() != to->topology())
    return nullptr;
  if (from == to)
    return to;
  if (from->topology() == PhMesh3d::Topology::Lines) {
    const auto old = from->vertices(), now = to->vertices();
    if (old.size() != now.size() || shares.size() != old.size())
      return nullptr;
    std::vector<Vertex> out(now.begin(), now.end());
    for (size_t v = 0; v < out.size(); ++v)
      out[v].position = PhVector3f(
          Vector3f(old[v].position.toEigen() +
                   (now[v].position - old[v].position).toEigen() * shares[v]));
    return withVertices(*to, out);
  }
  Soup soup = soupOf(*from);
  const Soup made = soupOf(*to);
  if (made.vertices.size() != soup.vertices.size() ||
      made.indices != soup.indices || shares.size() != soup.vertices.size())
    return nullptr;
  const Points points = pointsOf(soup.vertices);
  std::vector<float> share(points.at.size(), 0.0f);
  std::vector<uint32_t> count(points.at.size(), 0);
  for (size_t v = 0; v < shares.size(); ++v) {
    share[points.of[v]] += shares[v];
    ++count[points.of[v]];
  }
  std::vector<Vector3f> at(soup.vertices.size());
  bool moves = false;
  for (size_t v = 0; v < at.size(); ++v) {
    const uint32_t p = points.of[v];
    const Vector3f old = soup.vertices[v].position.toEigen();
    const Vector3f now = made.vertices[v].position.toEigen();
    moves |= old != now;
    at[v] = old + (now - old) * (share[p] / static_cast<float>(count[p]));
    // Whatever else it was given, but its normal, which goes by the place.
    const PhVector3f position = soup.vertices[v].position,
                     normal = soup.vertices[v].normal;
    soup.vertices[v] = made.vertices[v];
    soup.vertices[v].position = position;
    soup.vertices[v].normal = normal;
  }
  return moves ? turned(*to, soup, points, at) : to;
}

PhColor colorAt(const PhImage &picture, const PhVector2f &uv) {
  const int width = picture.width(), height = picture.height();
  // 1 is the last of it and not the first again: an edge keeps its side.
  const auto place = [](float at, int size) {
    const float within = at >= 0.0f && at <= 1.0f ? at : at - std::floor(at);
    return std::clamp(within * static_cast<float>(size) - 0.5f, 0.0f,
                      static_cast<float>(size - 1));
  };
  const float x = place(uv.x(), width), y = place(uv.y(), height);
  const int left = static_cast<int>(x), top = static_cast<int>(y);
  const int right = std::min(left + 1, width - 1),
            below = std::min(top + 1, height - 1);
  const PhColor a = picture.getPixel(left, top),
                b = picture.getPixel(right, top),
                c = picture.getPixel(left, below),
                d = picture.getPixel(right, below);
  const auto between = [&](float PhColor::*part) {
    return std::lerp(std::lerp(a.*part, b.*part, x - left),
                     std::lerp(c.*part, d.*part, x - left), y - top);
  };
  return {between(&PhColor::r), between(&PhColor::g), between(&PhColor::b),
          between(&PhColor::a)};
}

float brightness(const PhImage &picture, const PhVector2f &uv) {
  const PhColor color = colorAt(picture, uv);
  return color.r * 0.2126f + color.g * 0.7152f + color.b * 0.0722f;
}

Mesh metaballs(std::span<const Ball> balls, float reach, float cell,
               int mostCells, float *used) {
  // How much of a ball there is, by the squared distance in radii: 1 at its
  // surface, more within, and none from 1 + reach on.
  const float edge = 1.0f + std::max(reach, 0.02f);
  const float outer = edge * edge;
  const float unit = 1.0f / std::pow(1.0f - 1.0f / outer, 3.0f);
  struct Held {
    Eigen::Matrix3f turn; // into the ball, where its radius is 1
    Vector3f middle, reach;
  };
  std::vector<Held> held;
  Vector3f low = Vector3f::Constant(std::numeric_limits<float>::max());
  Vector3f high = -low;
  for (const Ball &ball : balls) {
    const Eigen::Matrix4f place = ball.place.toEigen();
    const Eigen::Matrix3f shape = place.topLeftCorner<3, 3>();
    if (!place.allFinite() || std::abs(shape.determinant()) < 1e-18f)
      continue;
    Held one{shape.inverse(), place.topRightCorner<3, 1>(),
             shape.rowwise().norm() * edge};
    low = low.cwiseMin(one.middle - one.reach);
    high = high.cwiseMax(one.middle + one.reach);
    held.push_back(one);
  }
  cell = std::max(cell, 1e-5f);
  if (!held.empty())
    cell =
        std::max(cell, (high - low).maxCoeff() / float(std::max(mostCells, 4)));
  if (used)
    *used = cell;
  auto empty = std::make_shared<PhMesh3d>();
  if (held.empty())
    return empty;

  // Samples at the corners of the cells, one more all around than there is
  // anything at, so that the surface always closes.
  Grid grid(low - Vector3f::Constant(cell), high, cell);
  std::ranges::fill(grid.field, -1.0f);
  for (const Held &ball : held) {
    const Eigen::Vector3i from = ((ball.middle - ball.reach - grid.low) / cell)
                                     .array()
                                     .floor()
                                     .cast<int>()
                                     .max(0);
    const Eigen::Vector3i to = ((ball.middle + ball.reach - grid.low) / cell)
                                   .array()
                                   .ceil()
                                   .cast<int>()
                                   .min(grid.size.array() - 1);
    const Vector3f along = ball.turn.col(0) * cell;
    for (int z = from.z(); z <= to.z(); ++z)
      for (int y = from.y(); y <= to.y(); ++y) {
        Vector3f at = ball.turn * (grid.place(from.x(), y, z) - ball.middle);
        float *row = &grid.field[grid.at(0, y, z)];
        for (int x = from.x(); x <= to.x(); ++x, at += along) {
          const float left = 1.0f - at.squaredNorm() / outer;
          if (left > 0.0f)
            row[x] += left * left * left * unit;
        }
      }
  }
  // How much there is at a place, and the way it gets more.
  const auto read = [&](const Vector3f &place, Vector3f &rise) {
    float sum = 0.0f;
    rise.setZero();
    for (const Held &ball : held) {
      const Vector3f at = ball.turn * (place - ball.middle);
      const float left = 1.0f - at.squaredNorm() / outer;
      if (left <= 0.0f)
        continue;
      sum += left * left * left * unit;
      rise -= ball.turn.transpose() * at * (6.0f * left * left * unit / outer);
    }
    return sum;
  };

  return grid.surface([&](Vector3f place) {
    // That is near the surface; these steps are onto it.
    Vector3f rise;
    for (int step = 0; step < 3; ++step) {
      const float amount = read(place, rise);
      const float steep = rise.squaredNorm();
      if (steep < 1e-12f)
        break;
      Vector3f by = rise * ((1.0f - amount) / steep);
      const float length = by.norm();
      if (length > cell * 0.25f)
        by *= cell * 0.25f / length;
      place += by;
    }
    read(place, rise);
    return vertexAt(place, -rise);
  });
}

} // namespace PhMeshModify
