#include "core/PhTsdfVolume.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace {

// As PhVoxelGrid keys its voxels: 21 bits an axis, z in the high bits.
constexpr int64_t kOffset = int64_t{1} << 20;
constexpr uint64_t kMask = (uint64_t{1} << 21) - 1;

uint64_t keyOf(int x, int y, int z) {
  return (static_cast<uint64_t>(int64_t{z} + kOffset) & kMask) << 42 |
         (static_cast<uint64_t>(int64_t{y} + kOffset) & kMask) << 21 |
         (static_cast<uint64_t>(int64_t{x} + kOffset) & kMask);
}

std::array<int, 3> indexOfKey(uint64_t key) {
  return {static_cast<int>(int64_t(key & kMask) - kOffset),
          static_cast<int>(int64_t((key >> 21) & kMask) - kOffset),
          static_cast<int>(int64_t(key >> 42) - kOffset)};
}

// A measurement counts for less behind the surface the further it is: what a
// ray passed after its point it never saw.
constexpr float kMaxWeight = 128.0f;

} // namespace

PhTsdfVolume::PhTsdfVolume(float voxelSize, float truncation) {
  setVoxelSize(voxelSize, truncation);
}

void PhTsdfVolume::setVoxelSize(float metres, float truncation) {
  _size = std::max(metres, 1e-4f);
  _truncation = truncation > 0.0f ? truncation : 3.0f * _size;
  _voxels.clear();
}

void PhTsdfVolume::clear() { _voxels.clear(); }

void PhTsdfVolume::integrate(const PhPointCloud &points,
                             const PhMatrix4f &sensorToVolume) {
  const Eigen::Matrix4f pose = sensorToVolume.toEigen();
  const Eigen::Vector3f origin = pose.block<3, 1>(0, 3);
  const float inverse = 1.0f / _size;
  // Steps of half a voxel along the ray reach every voxel it crosses.
  const float step = 0.5f * _size;
  for (uint32_t i = 0; i < points.getPointCount(); ++i) {
    PhVector3f local;
    if (!points.readPosition(i, local))
      continue;
    const Eigen::Vector3f l = local.toEigen();
    if (!l.allFinite() || l.squaredNorm() < 1e-12f)
      continue;
    PhColor color = PhColor::White;
    points.readColor(i, color);
    const Eigen::Vector3f point = pose.block<3, 3>(0, 0) * l + origin;
    const Eigen::Vector3f ray = point - origin;
    const float depth = ray.norm();
    const Eigen::Vector3f along = ray / depth;
    uint64_t last = ~uint64_t{0};
    for (float s = -_truncation; s <= _truncation; s += step) {
      if (depth + s <= 0.0f)
        continue;
      const Eigen::Vector3f at = point + along * s;
      const int x = static_cast<int>(std::floor(at.x() * inverse));
      const int y = static_cast<int>(std::floor(at.y() * inverse));
      const int z = static_cast<int>(std::floor(at.z() * inverse));
      const uint64_t key = keyOf(x, y, z);
      if (key == last)
        continue;
      last = key;
      // Measured to the voxel's centre, along the ray: how far in front of
      // the point it lies.
      const Eigen::Vector3f centre((x + 0.5f) * _size, (y + 0.5f) * _size,
                                   (z + 0.5f) * _size);
      const float distance = std::clamp(depth - along.dot(centre - origin),
                                        -_truncation, _truncation);
      const float weight =
          distance >= 0.0f ? 1.0f : 1.0f + distance / _truncation;
      if (weight <= 0.0f)
        continue;
      Voxel &voxel = _voxels[key];
      const float total = voxel.weight + weight;
      voxel.distance =
          (voxel.distance * voxel.weight + distance * weight) / total;
      voxel.r = (voxel.r * voxel.weight + color.r * weight) / total;
      voxel.g = (voxel.g * voxel.weight + color.g * weight) / total;
      voxel.b = (voxel.b * voxel.weight + color.b * weight) / total;
      voxel.weight = std::min(total, kMaxWeight);
      ++voxel.seen;
    }
  }
}

std::optional<PhTsdfVolume::Sample>
PhTsdfVolume::sampleAt(const PhVector3f &point) const {
  const float inverse = 1.0f / _size;
  const auto found =
      _voxels.find(keyOf(static_cast<int>(std::floor(point.x() * inverse)),
                         static_cast<int>(std::floor(point.y() * inverse)),
                         static_cast<int>(std::floor(point.z() * inverse))));
  if (found == _voxels.end())
    return std::nullopt;
  const Voxel &voxel = found->second;
  return Sample{voxel.distance, voxel.weight, voxel.seen,
                PhColor(voxel.r, voxel.g, voxel.b, 1.0f)};
}

PhMesh3d PhTsdfVolume::mesh(uint32_t minSeen) const {
  const auto valid = [&](int x, int y, int z) -> const Voxel * {
    const auto found = _voxels.find(keyOf(x, y, z));
    return found != _voxels.end() && found->second.seen >= minSeen
               ? &found->second
               : nullptr;
  };

  // A vertex in each cube of eight voxels (named by its lowest corner) whose
  // corners are all measured and not all on one side: where its edges cross
  // zero, on average.
  std::vector<PhMesh3d::Vertex> vertices;
  std::unordered_map<uint64_t, uint32_t> cubes;
  constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7},
                                 {0, 2}, {1, 3}, {4, 6}, {5, 7},
                                 {0, 4}, {1, 5}, {2, 6}, {3, 7}};
  std::vector<uint64_t> keys;
  keys.reserve(_voxels.size());
  for (const auto &[key, voxel] : _voxels)
    keys.push_back(key);
  // In key order, so the same volume gives the same mesh.
  std::ranges::sort(keys);
  for (const uint64_t key : keys) {
    const auto [x, y, z] = indexOfKey(key);
    const Voxel *corner[8];
    bool whole = true, inside = false, outside = false;
    for (int c = 0; c < 8 && whole; ++c) {
      corner[c] = valid(x + (c & 1), y + (c >> 1 & 1), z + (c >> 2 & 1));
      whole = corner[c] != nullptr;
      if (whole)
        (corner[c]->distance < 0.0f ? inside : outside) = true;
    }
    if (!whole || !inside || !outside)
      continue;
    Eigen::Vector3f sum = Eigen::Vector3f::Zero();
    Eigen::Vector3f colour = Eigen::Vector3f::Zero();
    int crossings = 0;
    for (const auto &[a, b] : kEdges) {
      const float da = corner[a]->distance, db = corner[b]->distance;
      if ((da < 0.0f) == (db < 0.0f))
        continue;
      const float t = da / (da - db);
      const Eigen::Vector3f pa(a & 1, a >> 1 & 1, a >> 2 & 1);
      const Eigen::Vector3f pb(b & 1, b >> 1 & 1, b >> 2 & 1);
      sum += pa + (pb - pa) * t;
      colour += Eigen::Vector3f(corner[a]->r, corner[a]->g, corner[a]->b) *
                    (1.0f - t) +
                Eigen::Vector3f(corner[b]->r, corner[b]->g, corner[b]->b) * t;
      ++crossings;
    }
    // The cube's corners are voxel centres: half a voxel past its index.
    const Eigen::Vector3f at = (Eigen::Vector3f(x, y, z) + sum / crossings +
                                Eigen::Vector3f::Constant(0.5f)) *
                               _size;
    PhMesh3d::Vertex vertex{};
    vertex.position = PhVector3f(at.x(), at.y(), at.z());
    vertex.normal = PhVector3f::Zero();
    colour /= static_cast<float>(crossings);
    vertex.color = PhColor(colour.x(), colour.y(), colour.z(), 1.0f);
    vertex.texCoord = PhVector2f(0.0f, 0.0f);
    cubes.emplace(key, static_cast<uint32_t>(vertices.size()));
    vertices.push_back(vertex);
  }

  // A quad across each edge between two measured voxels that zero crosses,
  // joining the four cubes around it, facing the voxel in front.
  std::vector<uint32_t> indices;
  const auto cubeAt = [&](int x, int y, int z) -> std::optional<uint32_t> {
    const auto found = cubes.find(keyOf(x, y, z));
    if (found == cubes.end())
      return std::nullopt;
    return found->second;
  };
  const auto position = [&](uint32_t v) {
    return vertices[v].position.toEigen();
  };
  for (const uint64_t key : keys) {
    const auto [x, y, z] = indexOfKey(key);
    const Voxel *from = valid(x, y, z);
    if (!from)
      continue;
    for (int axis = 0; axis < 3; ++axis) {
      int next[3] = {x, y, z};
      ++next[axis];
      const Voxel *to = valid(next[0], next[1], next[2]);
      if (!to || (from->distance < 0.0f) == (to->distance < 0.0f))
        continue;
      // The four cubes sharing the edge: back along the other two axes.
      const int u = (axis + 1) % 3, v = (axis + 2) % 3;
      std::optional<uint32_t> around[4];
      bool all = true;
      for (int c = 0; c < 4 && all; ++c) {
        int at[3] = {x, y, z};
        // Round the edge in order: (0, 0), (1, 0), (1, 1), (0, 1).
        at[u] -= (c == 1 || c == 2) ? 1 : 0;
        at[v] -= (c >= 2) ? 1 : 0;
        around[c] = cubeAt(at[0], at[1], at[2]);
        all = around[c].has_value();
      }
      if (!all)
        continue;
      // Out is towards the voxel in front of the surface.
      Eigen::Vector3f out = Eigen::Vector3f::Zero();
      out[axis] = from->distance < 0.0f ? 1.0f : -1.0f;
      uint32_t quad[4] = {*around[0], *around[1], *around[2], *around[3]};
      // (b - a) x (c - a) faces out: the engine's front, wound clockwise in
      // its left-handed space.
      const Eigen::Vector3f facing =
          (position(quad[1]) - position(quad[0]))
              .cross(position(quad[2]) - position(quad[0]));
      if (facing.dot(out) < 0.0f)
        std::swap(quad[1], quad[3]);
      for (const uint32_t index :
           {quad[0], quad[1], quad[2], quad[0], quad[2], quad[3]})
        indices.push_back(index);
    }
  }

  // A cube on the rim of what was measured has a vertex but no face: left
  // out, as it has no way to face.
  std::vector<uint32_t> renumbered(vertices.size(), ~uint32_t{0});
  std::vector<PhMesh3d::Vertex> used;
  used.reserve(vertices.size());
  for (uint32_t &index : indices) {
    if (renumbered[index] == ~uint32_t{0}) {
      renumbered[index] = static_cast<uint32_t>(used.size());
      used.push_back(vertices[index]);
    }
    index = renumbered[index];
  }
  vertices = std::move(used);

  // Each vertex's normal: the faces around it, by their area.
  for (size_t t = 0; t + 2 < indices.size(); t += 3) {
    const uint32_t a = indices[t], b = indices[t + 1], c = indices[t + 2];
    const Eigen::Vector3f n =
        (position(b) - position(a)).cross(position(c) - position(a));
    for (const uint32_t v : {a, b, c})
      vertices[v].normal = PhVector3f(vertices[v].normal.toEigen() + n);
  }
  for (PhMesh3d::Vertex &vertex : vertices) {
    const Eigen::Vector3f n = vertex.normal.toEigen();
    const float length = n.norm();
    vertex.normal =
        length > 0.0f ? PhVector3f(n / length) : PhVector3f(0.0f, 1.0f, 0.0f);
  }

  PhMesh3d mesh;
  if (indices.empty())
    return mesh;
  PhByteArray vertexData(vertices.size() * sizeof(PhMesh3d::Vertex));
  std::memcpy(vertexData.data(), vertices.data(), vertexData.size());
  PhByteArray indexData(indices.size() * sizeof(uint32_t));
  std::memcpy(indexData.data(), indices.data(), indexData.size());
  mesh.setVertexData(std::move(vertexData),
                     static_cast<uint32_t>(vertices.size()));
  mesh.setIndexData(std::move(indexData),
                    static_cast<uint32_t>(indices.size()));
  mesh.addSubMesh({0, static_cast<uint32_t>(indices.size()), 0, 0});
  return mesh;
}
