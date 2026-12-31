#pragma once

#include "core/PhMesh3d.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>
#include <vector>

#include <Eigen/Core>

// What the ones that change a mesh share (PhMeshModify): its triangles to work
// on, and which of its vertices and edges are the same place.
namespace PhMeshParts {

using Mesh = std::shared_ptr<PhMesh3d>;
using Vertex = PhMesh3d::Vertex;
constexpr uint32_t kNone = std::numeric_limits<uint32_t>::max();

// Triangles with their own indices, a sub-mesh a range of them.
struct Soup {
  std::vector<Vertex> vertices;
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
};

Soup soupOf(const PhMesh3d &mesh);

Mesh meshOf(const std::vector<Vertex> &vertices,
            const std::vector<uint32_t> &indices,
            const std::vector<PhMesh3d::PhSubMesh3d> &ranges);
// The same mesh with other vertices, as many.
Mesh withVertices(const PhMesh3d &mesh, const std::vector<Vertex> &vertices);

inline uint64_t mixed(uint64_t bits) {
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
  std::vector<Eigen::Vector3f> at;
};

Points pointsOf(const std::vector<Vertex> &vertices);

// Without the triangles that have two corners in one place, as a ball has at
// its poles: they would come between their neighbours.
void dropEmpty(Soup &soup, const Points &points);

// 1 where a triangle's corners go round so that they face its normals, -1
// where they go the other way.
float windingOf(const Soup &soup);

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
              const std::vector<uint32_t> &pointOf);

// The place of a triangle that is nearest to one in space.
struct Nearest {
  float squared = 0.0f;
  std::array<float, 3> share{}; // of its corners
};
Nearest nearestOn(const Eigen::Vector3f &a, const Eigen::Vector3f &b,
                  const Eigen::Vector3f &c, const Eigen::Vector3f &p);

using Segment = std::pair<uint32_t, uint32_t>;

// Segments one after the other until they come round. What touches itself at a
// point is a ring on either side of it. `left` counts those that end somewhere.
std::vector<std::vector<uint32_t>> ringsOf(const std::vector<Segment> &segments,
                                           int &left);
// Triangles within the rings, counterclockwise about `normal`: each corner a
// point of `at`, or one that is new, where rings cross, and is put there. Parts
// that overlap are one, and a ring the other way round is a hole.
std::vector<uint32_t> filled(const std::vector<std::vector<uint32_t>> &rings,
                             std::vector<Eigen::Vector3f> &at,
                             const Eigen::Vector3f &normal);

// Numbers at the corners of a grid of cubes, and the surface where they go
// through 0: what is above is within it. Naive surface nets, a vertex in each
// cube the surface goes through, and four of them joined across each edge of
// the grid it crosses. It closes only when all the outermost are below 0.
struct Grid {
  Eigen::Vector3f low = Eigen::Vector3f::Zero();
  float cell = 1.0f;
  Eigen::Vector3i size = Eigen::Vector3i::Zero(); // corners
  std::vector<float> field;

  // Room for all from `low` to `high`, 0 everywhere.
  Grid(const Eigen::Vector3f &low, const Eigen::Vector3f &high, float cell);

  size_t at(int x, int y, int z) const {
    return (size_t(z) * size.y() + y) * size.x() + x;
  }
  Eigen::Vector3f place(int x, int y, int z) const {
    return low + Eigen::Vector3f(float(x), float(y), float(z)) * cell;
  }
  // The way it gets more there, between the corners.
  Eigen::Vector3f rise(const Eigen::Vector3f &place) const;

  // `finish` makes the vertex of a place on it.
  template <typename Finish> Mesh surface(const Finish &finish) const;

private:
  // The place in one cube; false when it does not go through.
  bool crosses(int x, int y, int z, Eigen::Vector3f &place) const;
  Mesh joined(const std::vector<uint32_t> &vertexOf,
              const std::vector<Vertex> &vertices) const;
};

template <typename Finish> Mesh Grid::surface(const Finish &finish) const {
  std::vector<uint32_t> vertexOf(field.size(), kNone);
  std::vector<Vertex> vertices;
  Eigen::Vector3f place;
  for (int z = 0; z + 1 < size.z(); ++z)
    for (int y = 0; y + 1 < size.y(); ++y)
      for (int x = 0; x + 1 < size.x(); ++x)
        if (crosses(x, y, z, place)) {
          vertexOf[at(x, y, z)] = static_cast<uint32_t>(vertices.size());
          vertices.push_back(finish(place));
        }
  return joined(vertexOf, vertices);
}

// A vertex of a surface that was never laid out: white, and its UV the place
// from the front, in units.
Vertex vertexAt(const Eigen::Vector3f &place, const Eigen::Vector3f &normal);

} // namespace PhMeshParts
