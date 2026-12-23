#include "core/PhMeshModify.hpp"

#include "core/PhByteArray.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numbers>
#include <numeric>
#include <unordered_map>
#include <vector>

namespace {

using Vertex = PhMesh3d::Vertex;
using Eigen::Vector3f;
constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();

// Triangles with their own indices, a sub-mesh a range of them.
struct Soup {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
};

Soup soupOf(const PhMesh3d &mesh) {
  Soup out;
  const auto held = mesh.vertices();
  out.vertices.assign(held.begin(), held.end());
  std::vector<uint32_t> all;
  if (mesh.indexCount() > 0) {
    const auto *data =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    all.assign(data, data + mesh.indexCount());
  } else {
    all.resize(held.size());
    std::iota(all.begin(), all.end(), 0u);
  }
  auto subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    subMeshes.push_back({0, static_cast<uint32_t>(all.size()), 0, 0});
  out.indices.reserve(all.size());
  for (const auto &sub : subMeshes) {
    const size_t end =
        std::min<size_t>(size_t(sub.firstIndex) + sub.indexCount, all.size());
    const auto first = static_cast<uint32_t>(out.indices.size());
    for (size_t i = sub.firstIndex; i + 2 < end; i += 3) {
      std::array<uint32_t, 3> corner;
      bool valid = true;
      for (size_t k = 0; k < 3; ++k) {
        corner[k] = all[i + k] + static_cast<uint32_t>(sub.vertexOffset);
        valid = valid && corner[k] < held.size();
      }
      if (valid)
        out.indices.insert(out.indices.end(), corner.begin(), corner.end());
    }
    out.ranges.push_back({first,
                          static_cast<uint32_t>(out.indices.size()) - first, 0,
                          sub.materialSlotIndex});
  }
  return out;
}

void setVertices(PhMesh3d &mesh, const std::vector<Vertex> &vertices) {
  mesh.setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  vertices.size() * sizeof(Vertex)),
      static_cast<uint32_t>(vertices.size()));
}

PhMeshModify::Mesh meshOf(const std::vector<Vertex> &vertices,
                          const std::vector<uint32_t> &indices,
                          const std::vector<PhMesh3d::PhSubMesh3d> &ranges) {
  auto mesh = std::make_shared<PhMesh3d>();
  setVertices(*mesh, vertices);
  mesh->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(indices.data()),
                  indices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(indices.size()));
  for (const auto &range : ranges)
    mesh->addSubMesh(range);
  return mesh;
}

// The same mesh with other vertices, as many.
PhMeshModify::Mesh withVertices(const PhMesh3d &mesh,
                                const std::vector<Vertex> &vertices) {
  auto out = std::make_shared<PhMesh3d>();
  out->setTopology(mesh.topology());
  setVertices(*out, vertices);
  if (mesh.indexCount() > 0)
    out->setIndexData(mesh.indexData(), mesh.indexCount());
  for (const auto &sub : mesh.subMeshes())
    out->addSubMesh(sub);
  return out;
}

uint64_t mixed(uint64_t bits) {
  bits = (bits ^ (bits >> 30)) * 0xbf58476d1ce4e5b9ull;
  bits = (bits ^ (bits >> 27)) * 0x94d049bb133111ebull;
  return bits ^ (bits >> 31);
}

// From a pair of numbers to one: open addressing, since there is one for each
// edge of a mesh and a node apiece takes longer than all the rest.
class Pairs {
public:
  explicit Pairs(size_t expected) {
    size_t size = 16;
    while (size < expected * 2)
      size *= 2;
    _keys.assign(size, kEmpty);
    _values.resize(size);
  }
  // The number held for it, with `added` where there was none.
  uint32_t &at(uint32_t a, uint32_t b, bool &added) {
    if ((_count + 1) * 2 > _keys.size())
      grow();
    const uint64_t key = keyOf(a, b);
    size_t slot = mixed(key) & (_keys.size() - 1);
    while (_keys[slot] != kEmpty && _keys[slot] != key)
      slot = (slot + 1) & (_keys.size() - 1);
    added = _keys[slot] == kEmpty;
    if (added) {
      _keys[slot] = key;
      ++_count;
    }
    return _values[slot];
  }

private:
  static constexpr uint64_t kEmpty = std::numeric_limits<uint64_t>::max();
  static uint64_t keyOf(uint32_t a, uint32_t b) {
    return (uint64_t(std::min(a, b)) << 32) | std::max(a, b);
  }
  void grow() {
    std::vector<uint64_t> keys(_keys.size() * 2, kEmpty);
    std::vector<uint32_t> values(keys.size());
    for (size_t i = 0; i < _keys.size(); ++i) {
      if (_keys[i] == kEmpty)
        continue;
      size_t slot = mixed(_keys[i]) & (keys.size() - 1);
      while (keys[slot] != kEmpty)
        slot = (slot + 1) & (keys.size() - 1);
      keys[slot] = _keys[i];
      values[slot] = _values[i];
    }
    _keys = std::move(keys);
    _values = std::move(values);
  }

  std::vector<uint64_t> _keys;
  std::vector<uint32_t> _values;
  size_t _count = 0;
};

// Which vertices are in one place, to a hundred thousandth of the mesh: where a
// ring closes, the last is not quite the first.
struct Points {
  std::vector<uint32_t> of; // by vertex
  std::vector<Vector3f> at;
};

Points pointsOf(const std::vector<Vertex> &vertices) {
  Points out;
  out.of.assign(vertices.size(), kNone);
  if (vertices.empty())
    return out;
  Vector3f low = vertices.front().position.toEigen(), high = low;
  for (const Vertex &vertex : vertices) {
    low = low.cwiseMin(vertex.position.toEigen());
    high = high.cwiseMax(vertex.position.toEigen());
  }
  const float near = std::max((high - low).norm() * 1e-5f, 1e-12f);
  // Cells of many times that, so that hardly a point is near another cell; set
  // off a little, since many a point is at a round number.
  const float cell = near * 16.0f;
  low -= Vector3f::Constant(cell * 0.37f);
  const auto keyOf = [](const std::array<int64_t, 3> &at) {
    return mixed(uint64_t(at[0]) * 0x9e3779b97f4a7c15ull ^
                 mixed(uint64_t(at[1]) * 0xd6e8feb86659fd93ull ^
                       mixed(uint64_t(at[2]))));
  };
  std::unordered_map<uint64_t, uint32_t> first; // by cell
  first.reserve(vertices.size());
  std::vector<uint32_t> next; // in the same cell, by point
  for (size_t v = 0; v < vertices.size(); ++v) {
    const Vector3f position = vertices[v].position.toEigen();
    std::array<int64_t, 3> middle;
    std::array<int, 3> beside{0, 0, 0};
    for (int axis = 0; axis < 3; ++axis) {
      const double place = double(position[axis] - low[axis]) / cell;
      middle[axis] = std::isfinite(place) ? int64_t(std::floor(place)) : 0;
      const double within = place - std::floor(place);
      if (within < 1.0 / 16.0)
        beside[axis] = -1;
      else if (within > 15.0 / 16.0)
        beside[axis] = 1;
    }
    uint32_t found = kNone;
    for (int corner = 0; corner < 8 && found == kNone; ++corner) {
      std::array<int64_t, 3> at = middle;
      bool other = true;
      for (int axis = 0; axis < 3; ++axis)
        if (corner & (1 << axis)) {
          other = other && beside[axis] != 0;
          at[axis] += beside[axis];
        }
      if (!other)
        continue;
      const auto cellOf = first.find(keyOf(at));
      if (cellOf == first.end())
        continue;
      for (uint32_t p = cellOf->second; p != kNone; p = next[p])
        if ((out.at[p] - position).squaredNorm() <= near * near) {
          found = p;
          break;
        }
    }
    if (found == kNone) {
      found = static_cast<uint32_t>(out.at.size());
      out.at.push_back(position);
      const auto [held, added] = first.try_emplace(keyOf(middle), found);
      next.push_back(added ? kNone : held->second);
      held->second = found;
    }
    out.of[v] = found;
  }
  return out;
}

// 1 where a triangle's corners go round so that they face its normals, -1
// where they go the other way.
float windingOf(const Soup &soup) {
  float agreement = 0.0f;
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const Vertex &a = soup.vertices[soup.indices[i]],
                 &b = soup.vertices[soup.indices[i + 1]],
                 &c = soup.vertices[soup.indices[i + 2]];
    const Vector3f pa = a.position.toEigen();
    const Vector3f cross =
        (b.position.toEigen() - pa).cross(c.position.toEigen() - pa);
    agreement +=
        cross.dot(a.normal.toEigen() + b.normal.toEigen() + c.normal.toEigen());
  }
  return agreement < 0.0f ? -1.0f : 1.0f;
}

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

struct Edge {
  uint32_t a = 0, b = 0;           // points
  std::array<uint32_t, 2> across;  // the points facing it
  std::array<uint32_t, 2> corners; // where it starts, in the indices
  uint32_t faces = 0;
  bool sharp = false;
};

// Every edge between points, and for each corner the edge that starts there.
struct Edges {
  std::vector<Edge> all;
  std::vector<uint32_t> from;
};
Edges edgesOf(const std::vector<uint32_t> &indices,
              const std::vector<uint32_t> &pointOf) {
  Edges out;
  out.from.resize(indices.size());
  Pairs held(indices.size() / 2 + 16);
  for (size_t i = 0; i + 2 < indices.size(); i += 3)
    for (size_t k = 0; k < 3; ++k) {
      const uint32_t a = pointOf[indices[i + k]],
                     b = pointOf[indices[i + (k + 1) % 3]],
                     c = pointOf[indices[i + (k + 2) % 3]];
      bool added = false;
      uint32_t &number = held.at(a, b, added);
      if (added) {
        number = static_cast<uint32_t>(out.all.size());
        out.all.push_back({.a = a, .b = b});
      }
      out.from[i + k] = number;
      Edge &edge = out.all[number];
      if (edge.faces < 2) {
        edge.across[edge.faces] = c;
        edge.corners[edge.faces] = static_cast<uint32_t>(i + k);
      }
      ++edge.faces;
    }
  return out;
}

// Normals anew: smooth, but for across the edges that are sharp.
void drawNormals(Soup &soup, const Round &round, float winding) {
  Edges edges = edgesOf(soup.indices, round.of);
  {
    Pairs sharp(round.sharp.size() + 16);
    bool added = false;
    for (const auto &[a, b] : round.sharp)
      sharp.at(a, b, added) = 1;
    for (Edge &edge : edges.all) {
      uint32_t &held = sharp.at(edge.a, edge.b, added);
      if (added)
        held = 0;
      edge.sharp = held != 0;
    }
  }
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
    if (round.of[soup.indices[one]] == round.of[soup.indices[other]]) {
      join(one, other);
      join(nextOf(one), nextOf(other));
    } else {
      join(one, nextOf(other));
      join(nextOf(one), other);
    }
  }
  std::vector<Vector3f> facing(soup.indices.size(), Vector3f::Zero());
  for (size_t i = 0; i + 2 < soup.indices.size(); i += 3) {
    const Vector3f &a = round.at[round.of[soup.indices[i]]],
                   &b = round.at[round.of[soup.indices[i + 1]]],
                   &c = round.at[round.of[soup.indices[i + 2]]];
    const Vector3f cross = (b - a).cross(c - a) * winding;
    for (uint32_t k = 0; k < 3; ++k)
      facing[rootOf(static_cast<uint32_t>(i + k))] += cross;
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
  // A triangle with two corners in one place has no area, and nothing across
  // from its third.
  for (auto &range : soup.ranges) {
    uint32_t kept = range.firstIndex;
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const uint32_t a = points.of[soup.indices[i]],
                     b = points.of[soup.indices[i + 1]],
                     c = points.of[soup.indices[i + 2]];
      if (a == b || b == c || c == a)
        continue;
      for (uint32_t k = 0; k < 3; ++k)
        soup.indices[kept + k] = soup.indices[i + k];
      kept += 3;
    }
    range.indexCount = kept - range.firstIndex;
  }
  {
    std::vector<uint32_t> packed;
    packed.reserve(soup.indices.size());
    for (auto &range : soup.ranges) {
      const auto first = static_cast<uint32_t>(packed.size());
      packed.insert(packed.end(), soup.indices.begin() + range.firstIndex,
                    soup.indices.begin() + range.firstIndex + range.indexCount);
      range.firstIndex = first;
    }
    soup.indices = std::move(packed);
  }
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
        Pairs sharp(state.sharp.size() + 16);
        bool added = false;
        for (const auto &[a, b] : state.sharp)
          sharp.at(a, b, added) = 1;
        for (Edge &edge : edges.all) {
          uint32_t &held = sharp.at(edge.a, edge.b, added);
          if (added)
            held = 0;
          edge.sharp = held != 0;
        }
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
    drawNormals(soup, state, winding);
  }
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
  low -= Vector3f::Constant(cell);
  const Eigen::Vector3i size =
      ((high - low) / cell).array().ceil().cast<int>() + 2;
  const auto indexOf = [&](int x, int y, int z) {
    return (size_t(z) * size.y() + y) * size.x() + x;
  };
  std::vector<float> field(indexOf(0, 0, size.z()), 0.0f);
  for (const Held &ball : held) {
    const Eigen::Vector3i from = ((ball.middle - ball.reach - low) / cell)
                                     .array()
                                     .floor()
                                     .cast<int>()
                                     .max(0);
    const Eigen::Vector3i to = ((ball.middle + ball.reach - low) / cell)
                                   .array()
                                   .ceil()
                                   .cast<int>()
                                   .min(size.array() - 1);
    const Vector3f along = ball.turn.col(0) * cell;
    for (int z = from.z(); z <= to.z(); ++z)
      for (int y = from.y(); y <= to.y(); ++y) {
        Vector3f at =
            ball.turn * (low + Vector3f(from.x(), y, z) * cell - ball.middle);
        float *row = &field[indexOf(0, y, z)];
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

  // Naive surface nets: a vertex in each cell the surface goes through, and
  // four of them joined across each edge of the grid it crosses.
  std::vector<uint32_t> vertexOf(field.size(), kNone);
  std::vector<Vertex> vertices;
  for (int z = 0; z + 1 < size.z(); ++z)
    for (int y = 0; y + 1 < size.y(); ++y)
      for (int x = 0; x + 1 < size.x(); ++x) {
        std::array<float, 8> corner;
        int within = 0;
        for (int c = 0; c < 8; ++c) {
          corner[c] =
              field[indexOf(x + (c & 1), y + (c >> 1 & 1), z + (c >> 2))];
          within += corner[c] >= 1.0f ? 1 : 0;
        }
        if (within == 0 || within == 8)
          continue;
        Vector3f sum = Vector3f::Zero();
        int crossings = 0;
        for (int c = 0; c < 8; ++c)
          for (int axis = 0; axis < 3; ++axis) {
            const int other = c | (1 << axis);
            if (other == c || (corner[c] >= 1.0f) == (corner[other] >= 1.0f))
              continue;
            Vector3f at(float(c & 1), float(c >> 1 & 1), float(c >> 2));
            at[axis] = (1.0f - corner[c]) / (corner[other] - corner[c]);
            sum += at;
            ++crossings;
          }
        Vector3f place =
            low + (Vector3f(x, y, z) + sum / float(crossings)) * cell;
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
        const Vector3f normal = rise.squaredNorm() > 1e-20f
                                    ? Vector3f(-rise.normalized())
                                    : Vector3f(Vector3f::UnitY());
        vertexOf[indexOf(x, y, z)] = static_cast<uint32_t>(vertices.size());
        vertices.push_back({PhVector3f(place), PhVector3f(normal),
                            PhColor(1.0f, 1.0f, 1.0f, 1.0f),
                            PhVector2f(place.x(), -place.y())});
      }
  std::vector<uint32_t> indices;
  for (int z = 1; z + 1 < size.z(); ++z)
    for (int y = 1; y + 1 < size.y(); ++y)
      for (int x = 1; x + 1 < size.x(); ++x) {
        const bool inside = field[indexOf(x, y, z)] >= 1.0f;
        for (int axis = 0; axis < 3; ++axis) {
          Eigen::Vector3i step = Eigen::Vector3i::Zero();
          step[axis] = 1;
          if (inside ==
              (field[indexOf(x + step.x(), y + step.y(), z + step.z())] >=
               1.0f))
            continue;
          // The four cells around the edge, in order around it.
          Eigen::Vector3i u = Eigen::Vector3i::Zero(),
                          v = Eigen::Vector3i::Zero();
          u[(axis + 1) % 3] = 1;
          v[(axis + 2) % 3] = 1;
          const auto cellAt = [&](const Eigen::Vector3i &back) {
            return vertexOf[indexOf(x - back.x(), y - back.y(), z - back.z())];
          };
          const uint32_t a = cellAt(u + v), b = cellAt(v),
                         c = cellAt(Eigen::Vector3i::Zero()), d = cellAt(u);
          if (a == kNone || b == kNone || c == kNone || d == kNone)
            continue;
          if (inside)
            indices.insert(indices.end(), {a, b, c, a, c, d});
          else
            indices.insert(indices.end(), {a, c, b, a, d, c});
        }
      }
  if (indices.empty())
    return empty;
  return meshOf(vertices, indices,
                {{0, static_cast<uint32_t>(indices.size()), 0, 0}});
}

} // namespace PhMeshModify
