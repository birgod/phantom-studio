#include "core/PhMeshLevels.hpp"

#include "core/PhMesh3d.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numeric>
#include <span>
#include <utility>

#include <meshoptimizer.h>

namespace {

// A level has at most this share of the triangles of the one before.
constexpr double kWorthwhile = 0.4;
constexpr size_t kFewest = 32;
constexpr int kMostSteps = 16;
// Of the longest side: coarser than that, a thing is a few pixels across.
constexpr float kCoarsest = 0.1f;

// A part is thinned out, not simplified, from where its radius is this many
// times the error, and where there are so many of them that it does not show
// which are gone.
constexpr float kSmall = 8.0f;
constexpr size_t kMany = 64;
constexpr float kLargest = 4.0f;

using Indices = std::vector<uint32_t>;

// What hangs together, wherever its normals or texture coordinates are cut.
struct Part {
  PhVector3f center = PhVector3f::Zero();
  float radius = 0.0f;
  float area = 0.0f;
  // It is left out once the share that is kept falls below this.
  float rank = 0.0f;
  bool isThinned = false;
  bool isGone = false;
  // Once it is thinned: its triangles by range, and how they were simplified.
  std::vector<std::pair<uint32_t, Indices>> pieces;
  float simplifiedTo = 0.0f;
  float leftArea = 0.0f;
  float scale = 1.0f;
};

class Leveller {
public:
  explicit Leveller(const PhMesh3d &mesh)
      : _mesh(mesh), _vertices(mesh.vertices()) {
    takeTriangles(mesh);
    if (_triangles < 2 * kFewest)
      return;
    findParts();
    weighAttributes();
  }

  std::vector<PhMeshLevel> make(const std::function<bool()> &isWanted) {
    std::vector<PhMeshLevel> levels;
    size_t before = _parts.empty() ? 0 : _triangles;
    // Where a triangle's own size begins to matter.
    float error = 0.15f * _edge;
    for (int step = 0; step < kMostSteps && before > kFewest && error > 0.0f &&
                       error < kCoarsest * _extent;
         ++step, error *= 2.0f) {
      if (isWanted && !isWanted())
        return {};
      simplifyTo(error);
      const size_t now = count();
      if (now == 0)
        break;
      if (now > before * kWorthwhile)
        continue;
      // What is thinner than the error is gone, though it may show that many
      // of them are: from where they are thinner still.
      auto mesh = gathered();
      const float covered = std::min(areaOf(*mesh) / _area, 1.0f);
      if (covered < 0.05f)
        break;
      levels.push_back({std::move(mesh), error / (covered * covered)});
      before = now;
    }
    return levels;
  }

private:
  const float *positions() const { return &_vertices[0].position.x(); }

  void takeTriangles(const PhMesh3d &mesh) {
    Indices all;
    if (mesh.indexCount() > 0) {
      const auto *data =
          reinterpret_cast<const uint32_t *>(mesh.indexData().data());
      all.assign(data, data + mesh.indexCount());
    } else {
      all.resize(_vertices.size());
      std::iota(all.begin(), all.end(), 0u);
    }
    std::vector<PhMesh3d::PhSubMesh3d> ranges = mesh.subMeshes();
    _isSplit = !ranges.empty();
    if (ranges.empty())
      ranges.push_back({0, static_cast<uint32_t>(all.size()), 0, 0});
    for (const auto &range : ranges) {
      _slots.push_back(range.materialSlotIndex);
      Indices &own = _solid.emplace_back();
      const size_t end = std::min<size_t>(
          size_t(range.firstIndex) + range.indexCount, all.size());
      for (size_t i = range.firstIndex; i + 2 < end; i += 3) {
        const uint32_t corners[3] = {all[i] + range.vertexOffset,
                                     all[i + 1] + range.vertexOffset,
                                     all[i + 2] + range.vertexOffset};
        if (std::ranges::all_of(corners, [&](uint32_t corner) {
              return corner < _vertices.size();
            }))
          own.insert(own.end(), corners, corners + 3);
      }
      _triangles += own.size() / 3;
    }
  }

  static float areaOf(const PhMesh3d &mesh) {
    const auto vertices = mesh.vertices();
    const auto *corners =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    double twice = 0.0;
    for (size_t i = 0; i + 2 < mesh.indexCount(); i += 3) {
      const PhVector3f &a = vertices[corners[i]].position;
      twice += (vertices[corners[i + 1]].position - a)
                   .cross(vertices[corners[i + 2]].position - a)
                   .length();
    }
    return static_cast<float>(twice / 2.0);
  }

  float areaOf(const Indices &indices) const {
    float twice = 0.0f;
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
      twice += crossOf(&indices[i]).length();
    return twice / 2.0f;
  }

  PhVector3f crossOf(const uint32_t *corners) const {
    const PhVector3f &a = _vertices[corners[0]].position;
    return (_vertices[corners[1]].position - a)
        .cross(_vertices[corners[2]].position - a);
  }

  void findParts() {
    std::vector<uint32_t> point(_vertices.size());
    meshopt_generatePositionRemap(point.data(), positions(), _vertices.size(),
                                  sizeof(PhMesh3d::Vertex));
    std::vector<uint32_t> up(_vertices.size());
    std::iota(up.begin(), up.end(), 0u);
    const auto rootOf = [&](uint32_t at) {
      while (up[at] != at)
        at = up[at] = up[up[at]];
      return at;
    };
    constexpr uint32_t kNone = ~0u;
    std::vector<uint32_t> usedBy(_vertices.size(), kNone);
    _lock.assign(_vertices.size(), 0);
    for (uint32_t range = 0; range < _solid.size(); ++range)
      for (size_t i = 0; i < _solid[range].size(); i += 3) {
        const uint32_t *corners = &_solid[range][i];
        const uint32_t root = rootOf(point[corners[0]]);
        up[rootOf(point[corners[1]])] = root;
        up[rootOf(point[corners[2]])] = root;
        // Where two sub-meshes meet they stay together.
        for (int k = 0; k < 3; ++k) {
          uint32_t &by = usedBy[point[corners[k]]];
          if (by == kNone)
            by = range;
          else if (by != range)
            _lock[point[corners[k]]] = meshopt_SimplifyVertex_Lock;
        }
      }
    // A picture that is cut there stays cut there.
    for (size_t i = 0; i < _vertices.size(); ++i)
      if (point[i] != i &&
          _vertices[i].texCoord != _vertices[point[i]].texCoord)
        _lock[point[i]] |= meshopt_SimplifyVertex_Protect;
    for (size_t i = 0; i < _vertices.size(); ++i)
      _lock[i] = _lock[point[i]];

    _partOf.assign(_vertices.size(), kNone);
    std::vector<uint32_t> partAt(_vertices.size(), kNone);
    std::vector<PhAABB> bounds;
    for (const Indices &indices : _solid)
      for (size_t i = 0; i < indices.size(); ++i) {
        uint32_t &part = partAt[rootOf(point[indices[i]])];
        if (part == kNone) {
          part = static_cast<uint32_t>(_parts.size());
          _parts.emplace_back();
          bounds.emplace_back();
        }
        _partOf[indices[i]] = part;
        bounds[part].expand(_vertices[indices[i]].position);
        if (i % 3 == 0)
          _parts[part].area += crossOf(&indices[i]).length() / 2.0f;
      }

    PhAABB whole;
    std::vector<PhVector3f> centers;
    for (size_t i = 0; i < _parts.size(); ++i) {
      _parts[i].center = (bounds[i].min + bounds[i].max) * 0.5f;
      _parts[i].radius = (bounds[i].max - bounds[i].min).length() * 0.5f;
      centers.push_back(_parts[i].center);
      _area += _parts[i].area;
      whole.expand(bounds[i].min);
      whole.expand(bounds[i].max);
    }
    const PhVector3f size = whole.max - whole.min;
    _extent = std::max({size.x(), size.y(), size.z()});
    _edge = std::sqrt(2.0f * _area / static_cast<float>(_triangles));

    // In the order of where they are, and each bit of that backwards: whatever
    // the share that is kept, it is as much of every place, and all of a
    // smaller one is in a larger one.
    std::vector<uint32_t> order(_parts.size());
    meshopt_spatialSortRemap(order.data(), &centers[0].x(), centers.size(),
                             sizeof(PhVector3f));
    for (size_t i = 0; i < _parts.size(); ++i) {
      uint32_t bits = order[i];
      bits = (bits >> 16) | (bits << 16);
      bits = ((bits & 0xff00ff00u) >> 8) | ((bits & 0x00ff00ffu) << 8);
      bits = ((bits & 0xf0f0f0f0u) >> 4) | ((bits & 0x0f0f0f0fu) << 4);
      bits = ((bits & 0xccccccccu) >> 2) | ((bits & 0x33333333u) << 2);
      bits = ((bits & 0xaaaaaaaau) >> 1) | ((bits & 0x55555555u) << 1);
      _parts[i].rank = static_cast<float>(bits * 0x1p-32);
    }
  }

  // How far a point is off by as much as a normal, or a texture coordinate, is.
  void weighAttributes() {
    double surface = 0.0, picture = 0.0;
    for (const Indices &indices : _solid)
      for (size_t i = 0; i < indices.size(); i += 3) {
        surface += crossOf(&indices[i]).length();
        const PhVector2f &a = _vertices[indices[i]].texCoord;
        const PhVector2f b = _vertices[indices[i + 1]].texCoord - a;
        const PhVector2f c = _vertices[indices[i + 2]].texCoord - a;
        picture += std::abs(b.x() * c.y() - b.y() * c.x());
      }
    const float across =
        picture > 0.0 ? static_cast<float>(std::sqrt(surface / picture)) : 0.0f;
    // As they lie in a vertex: normal, colour, texture coordinate.
    const float normal = 0.5f * _edge;
    _weights = {normal, normal, normal, normal, normal,
                normal, normal, across, across};
  }

  void simplify(Indices &indices, float error, unsigned options) const {
    if (indices.empty())
      return;
    PhAABB box;
    for (uint32_t index : indices)
      box.expand(_vertices[index].position);
    const PhVector3f size = box.max - box.min;
    const float extent = std::max({size.x(), size.y(), size.z()});
    if (extent <= 0.0f)
      return;
    // They count by that extent.
    std::array<float, 9> weights = _weights;
    for (float &weight : weights)
      weight /= extent;
    const size_t left = meshopt_simplifyWithAttributes(
        indices.data(), indices.data(), indices.size(), positions(),
        _vertices.size(), sizeof(PhMesh3d::Vertex), &_vertices[0].normal.x(),
        sizeof(PhMesh3d::Vertex), weights.data(), weights.size(), _lock.data(),
        0, error,
        options | meshopt_SimplifySparse | meshopt_SimplifyErrorAbsolute |
            meshopt_SimplifyPermissive);
    indices.resize(left);
  }

  void simplifyTo(float error) {
    size_t tiny = 0;
    for (const Part &part : _parts)
      tiny += part.radius < kSmall * error;
    if (tiny >= kMany)
      setApart(error);

    // Each step begins at the one before, whose errors come to as much again.
    for (Indices &indices : _solid)
      simplify(indices, error * 0.5f, meshopt_SimplifyPrune);

    for (Part &part : _parts) {
      if (!part.isThinned || part.isGone)
        continue;
      const float larger = std::min(1.0f + error / part.radius, kLargest);
      const float share = 1.0f / (larger * larger);
      if (part.rank >= share) {
        part.isGone = true;
        part.pieces.clear();
        continue;
      }
      if (const float to = std::min(error * 0.5f, part.radius * 0.25f);
          to > part.simplifiedTo * 1.2f) {
        part.simplifiedTo = to;
        simplifyPart(part, to);
      }
      part.scale = std::clamp(
          std::sqrt(part.area / std::max(part.leftArea * share, 1e-20f)), 1.0f,
          larger * 1.5f);
    }
  }

  // Coarser, but not so far that it is gone.
  void simplifyPart(Part &part, float error) const {
    auto pieces = part.pieces;
    float area = 0.0f;
    for (auto &[range, indices] : pieces) {
      simplify(indices, error, 0);
      area += areaOf(indices);
    }
    if (area < part.area * 0.5f)
      return;
    part.pieces = std::move(pieces);
    part.leftArea = area;
  }

  // What has become small enough to be thinned out is no longer solid.
  void setApart(float error) {
    for (Part &part : _parts)
      if (!part.isThinned && part.radius < kSmall * error) {
        part.isThinned = true;
        part.leftArea = part.area;
      }
    for (uint32_t range = 0; range < _solid.size(); ++range) {
      Indices &indices = _solid[range];
      size_t kept = 0;
      for (size_t i = 0; i < indices.size(); i += 3) {
        Part &part = _parts[_partOf[indices[i]]];
        if (!part.isThinned) {
          std::copy_n(&indices[i], 3, &indices[kept]);
          kept += 3;
          continue;
        }
        if (part.pieces.empty() || part.pieces.back().first != range)
          part.pieces.push_back({range, {}});
        Indices &own = part.pieces.back().second;
        own.insert(own.end(), &indices[i], &indices[i] + 3);
      }
      indices.resize(kept);
    }
  }

  size_t count() const {
    size_t indices = 0;
    for (const Indices &solid : _solid)
      indices += solid.size();
    for (const Part &part : _parts)
      for (const auto &piece : part.pieces)
        indices += piece.second.size();
    return indices / 3;
  }

  std::shared_ptr<PhMesh3d> gathered() const {
    std::vector<Indices> ranges = _solid;
    for (const Part &part : _parts)
      for (const auto &[range, indices] : part.pieces)
        ranges[range].insert(ranges[range].end(), indices.begin(),
                             indices.end());

    auto mesh = std::make_shared<PhMesh3d>();
    Indices all;
    for (size_t i = 0; i < ranges.size(); ++i) {
      if (_isSplit)
        mesh->addSubMesh({static_cast<uint32_t>(all.size()),
                          static_cast<uint32_t>(ranges[i].size()), 0,
                          _slots[i]});
      if (!ranges[i].empty())
        meshopt_optimizeVertexCache(ranges[i].data(), ranges[i].data(),
                                    ranges[i].size(), _vertices.size());
      all.insert(all.end(), ranges[i].begin(), ranges[i].end());
    }

    std::vector<uint32_t> placeOf(_vertices.size());
    const size_t used = meshopt_optimizeVertexFetchRemap(
        placeOf.data(), all.data(), all.size(), _vertices.size());
    std::vector<PhMesh3d::Vertex> vertices(used);
    for (size_t i = 0; i < _vertices.size(); ++i) {
      if (placeOf[i] == ~0u)
        continue;
      PhMesh3d::Vertex &vertex = vertices[placeOf[i]] = _vertices[i];
      const Part &part = _parts[_partOf[i]];
      if (part.isThinned)
        vertex.position =
            part.center + (vertex.position - part.center) * part.scale;
    }
    for (uint32_t &index : all)
      index = placeOf[index];
    mesh->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(PhMesh3d::Vertex)),
        static_cast<uint32_t>(vertices.size()));
    mesh->setIndexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(all.data()),
                    all.size() * sizeof(uint32_t)),
        static_cast<uint32_t>(all.size()));
    if (_mesh.hasSecondTexCoords()) {
      std::vector<PhVector2f> second(used);
      for (size_t i = 0; i < _vertices.size(); ++i)
        if (placeOf[i] != ~0u)
          second[placeOf[i]] = _mesh.secondTexCoords()[i];
      mesh->setSecondTexCoords(std::move(second));
    }
    return mesh;
  }

  const PhMesh3d &_mesh;
  std::span<const PhMesh3d::Vertex> _vertices;
  bool _isSplit = false;
  std::vector<uint32_t> _slots;
  // By sub-mesh, what is not thinned out.
  std::vector<Indices> _solid;
  size_t _triangles = 0;
  std::vector<Part> _parts;
  std::vector<uint32_t> _partOf;
  std::vector<unsigned char> _lock;
  std::array<float, 9> _weights{};
  float _extent = 0.0f;
  float _area = 0.0f;
  float _edge = 0.0f;
};

} // namespace

std::vector<PhMeshLevel>
phMakeMeshLevels(const PhMesh3d &mesh, const std::function<bool()> &isWanted) {
  if (!mesh.isValid() || mesh.topology() != PhMesh3d::Topology::Triangles)
    return {};
  return Leveller(mesh).make(isWanted);
}
