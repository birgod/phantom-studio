#include "core/PhMeshSimplify.hpp"

#include "core/PhMesh3d.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>
#include <unordered_map>
#include <vector>

#include <meshoptimizer.h>

namespace {

// A mesh's triangles as plain lists: absolute indices (each sub-mesh's
// vertexOffset applied), and the sub-meshes as ranges of them.
struct Triangles {
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
};

Triangles trianglesOf(const PhMesh3d &mesh) {
  Triangles out;
  std::vector<uint32_t> all;
  if (mesh.indexCount() > 0) {
    const auto *data =
        reinterpret_cast<const uint32_t *>(mesh.indexData().data());
    all.assign(data, data + mesh.indexCount());
  } else {
    // Without indices the vertices themselves are the triangle list.
    all.resize(mesh.vertexCount());
    std::iota(all.begin(), all.end(), 0u);
  }
  auto subMeshes = mesh.subMeshes();
  if (subMeshes.empty())
    subMeshes.push_back({0, static_cast<uint32_t>(all.size()), 0, 0});
  for (const auto &sub : subMeshes) {
    if (sub.firstIndex >= all.size())
      continue;
    const uint32_t end = std::min<uint32_t>(sub.firstIndex + sub.indexCount,
                                            static_cast<uint32_t>(all.size()));
    const uint32_t first = static_cast<uint32_t>(out.indices.size());
    for (uint32_t i = sub.firstIndex; i + 2 < end; i += 3)
      for (uint32_t k = 0; k < 3; ++k)
        out.indices.push_back(all[i + k] + sub.vertexOffset);
    out.ranges.push_back({first,
                          static_cast<uint32_t>(out.indices.size()) - first, 0,
                          sub.materialSlotIndex});
  }
  return out;
}

} // namespace

std::shared_ptr<const PhMesh3d>
phSimplifyCollisionMesh(const std::shared_ptr<const PhMesh3d> &mesh,
                        float error, size_t maxTriangles) {
  if (!mesh || !mesh->isValid() || error <= 0.0f ||
      mesh->topology() != PhMesh3d::Topology::Triangles)
    return mesh;

  const uint32_t vertexCount = mesh->vertexCount();
  const auto *vertices =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
  std::vector<uint32_t> indices;
  if (mesh->indexCount() > 0) {
    const auto *data =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    indices.assign(data, data + mesh->indexCount());
  } else {
    // Without indices the vertices themselves are the triangle list.
    indices.resize(vertexCount);
    std::iota(indices.begin(), indices.end(), 0u);
  }
  indices.resize(indices.size() - indices.size() % 3);
  if (indices.size() / 3 <= maxTriangles)
    return mesh;

  constexpr size_t kStride = sizeof(float) * 3;
  std::vector<float> positions(static_cast<size_t>(vertexCount) * 3);
  for (uint32_t i = 0; i < vertexCount; ++i) {
    positions[i * 3] = vertices[i].position.x();
    positions[i * 3 + 1] = vertices[i].position.y();
    positions[i * 3 + 2] = vertices[i].position.z();
  }

  // Welded by position: a flat-shaded STL repeats each corner once per face
  // around it, which is what normals need and a collider does not.
  std::vector<unsigned int> remap(vertexCount);
  const size_t unique =
      meshopt_generateVertexRemap(remap.data(), indices.data(), indices.size(),
                                  positions.data(), vertexCount, kStride);
  std::vector<uint32_t> welded(indices.size());
  meshopt_remapIndexBuffer(welded.data(), indices.data(), indices.size(),
                           remap.data());
  std::vector<float> weldedPositions(unique * 3);
  meshopt_remapVertexBuffer(weldedPositions.data(), positions.data(),
                            vertexCount, kStride, remap.data());

  // As far as the error allows, then -- if detail coarser than it still
  // leaves too much -- to the budget, at whatever it costs.
  std::vector<uint32_t> simplified(welded.size());
  float achieved = 0.0f;
  size_t count = meshopt_simplify(
      simplified.data(), welded.data(), welded.size(), weldedPositions.data(),
      unique, kStride, 0, error, meshopt_SimplifyErrorAbsolute, &achieved);
  if (count / 3 > maxTriangles) {
    std::vector<uint32_t> coarser(count);
    const size_t coarse = meshopt_simplifySloppy(
        coarser.data(), simplified.data(), count, weldedPositions.data(),
        unique, kStride, nullptr, maxTriangles * 3, 1.0f, &achieved);
    // Nothing left is no collider: keep what the error allowed instead.
    if (coarse >= 3) {
      simplified = std::move(coarser);
      count = coarse;
    }
  }
  if (count < 3)
    return mesh;
  simplified.resize(count);

  std::vector<float> compact(unique * 3);
  const size_t used =
      meshopt_optimizeVertexFetch(compact.data(), simplified.data(), count,
                                  weldedPositions.data(), unique, kStride);

  std::vector<PhMesh3d::Vertex> out(used);
  for (size_t i = 0; i < used; ++i)
    out[i] = {
        PhVector3f(compact[i * 3], compact[i * 3 + 1], compact[i * 3 + 2]),
        PhVector3f::Zero(), PhColor(1.0f, 1.0f, 1.0f, 1.0f),
        PhVector2f::Zero()};
  auto result = std::make_shared<PhMesh3d>();
  result->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(out.data()),
                  out.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(out.size()));
  result->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(simplified.data()),
                  simplified.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(simplified.size()));
  result->addSubMesh({0, static_cast<uint32_t>(simplified.size()), 0, 0});
  return result;
}

std::shared_ptr<PhMesh3d>
phSimplifyRenderMesh(const std::shared_ptr<PhMesh3d> &mesh, float error,
                     float creaseDegrees, float keep) {
  if (!mesh || !mesh->isValid() || error <= 0.0f ||
      mesh->topology() != PhMesh3d::Topology::Triangles)
    return mesh;
  Triangles source = trianglesOf(*mesh);
  if (source.indices.empty())
    return mesh;
  const size_t originalIndexCount = source.indices.size();

  // Welded by what a corner shows apart from its normal, which is made again
  // below: a flat-shaded export repeats each corner once per face.
  const size_t vertexCount = mesh->vertexCount();
  const auto *vertices =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
  std::vector<float> positions(vertexCount * 3), uvs(vertexCount * 2),
      colors(vertexCount * 4);
  bool textured = false;
  for (size_t i = 0; i < vertexCount; ++i) {
    const auto &v = vertices[i];
    positions[i * 3] = v.position.x();
    positions[i * 3 + 1] = v.position.y();
    positions[i * 3 + 2] = v.position.z();
    uvs[i * 2] = v.texCoord.x();
    uvs[i * 2 + 1] = v.texCoord.y();
    textured = textured || v.texCoord.x() != 0.0f || v.texCoord.y() != 0.0f;
    colors[i * 4] = v.color.r;
    colors[i * 4 + 1] = v.color.g;
    colors[i * 4 + 2] = v.color.b;
    colors[i * 4 + 3] = v.color.a;
  }
  const meshopt_Stream streams[] = {
      {positions.data(), 12, 12}, {uvs.data(), 8, 8}, {colors.data(), 16, 16}};
  std::vector<unsigned int> remap(vertexCount);
  const size_t unique = meshopt_generateVertexRemapMulti(
      remap.data(), source.indices.data(), source.indices.size(), vertexCount,
      streams, 3);
  meshopt_remapIndexBuffer(source.indices.data(), source.indices.data(),
                           source.indices.size(), remap.data());
  std::vector<float> weldedPositions(unique * 3), weldedUvs(unique * 2),
      weldedColors(unique * 4);
  meshopt_remapVertexBuffer(weldedPositions.data(), positions.data(),
                            vertexCount, 12, remap.data());
  meshopt_remapVertexBuffer(weldedUvs.data(), uvs.data(), vertexCount, 8,
                            remap.data());
  meshopt_remapVertexBuffer(weldedColors.data(), colors.data(), vertexCount, 16,
                            remap.data());

  // The faces around a point, wherever its texture is cut: a vertex on a seam
  // or at a pole sees only part of its fan otherwise.
  std::vector<unsigned int> pointOf(unique);
  meshopt_generatePositionRemap(pointOf.data(), weldedPositions.data(), unique,
                                12);

  // A triangle with two corners on one point has no area and no direction --
  // a sphere's pole is a row of them -- and only misleads the simplifier.
  for (auto &range : source.ranges) {
    uint32_t kept = range.firstIndex;
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const uint32_t a = pointOf[source.indices[i]],
                     b = pointOf[source.indices[i + 1]],
                     c = pointOf[source.indices[i + 2]];
      if (a == b || b == c || a == c)
        continue;
      for (uint32_t k = 0; k < 3; ++k)
        source.indices[kept + k] = source.indices[i + k];
      kept += 3;
    }
    range.indexCount = kept - range.firstIndex;
  }

  // Which way the surface faces at each point, from every triangle there
  // before any is taken away (in the mesh's own winding, whichever that is).
  const auto cornerAt = [&](uint32_t v) {
    return PhVector3f(weldedPositions[v * 3], weldedPositions[v * 3 + 1],
                      weldedPositions[v * 3 + 2]);
  };
  const auto crossOf = [&](const uint32_t *corner) {
    const PhVector3f a = cornerAt(corner[0]);
    return (cornerAt(corner[1]) - a).cross(cornerAt(corner[2]) - a);
  };
  std::vector<PhVector3f> facing(unique, PhVector3f::Zero());
  for (const auto &range : source.ranges)
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const PhVector3f cross = crossOf(&source.indices[i]);
      for (uint32_t k = 0; k < 3; ++k)
        facing[pointOf[source.indices[i + k]]] += cross;
    }

  // And whether it is smooth there: every face around the point within half
  // the crease of the way they face together (at an edge between two faces
  // each is half the bend away). Decided on the whole surface, since what the
  // simplifier leaves at a curved point can be a sliver standing well off it.
  const float halfCrease =
      std::cos(creaseDegrees * std::numbers::pi_v<float> / 360.0f);
  std::vector<char> smoothAt(unique, 1);
  for (const auto &range : source.ranges)
    for (uint32_t i = range.firstIndex; i < range.firstIndex + range.indexCount;
         i += 3) {
      const PhVector3f cross = crossOf(&source.indices[i]);
      for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t point = pointOf[source.indices[i + k]];
        const PhVector3f &around = facing[point];
        if (cross.dot(around) < halfCrease * cross.length() * around.length())
          smoothAt[point] = 0;
      }
    }

  // Each sub-mesh on its own. Where it meets another is a border to it, and
  // held where it is, or the two would part.
  const unsigned int options =
      meshopt_SimplifyErrorAbsolute |
      (source.ranges.size() > 1 ? meshopt_SimplifyLockBorder : 0u);
  const float uvWeights[2] = {1.0f, 1.0f};
  std::vector<uint32_t> indices;
  std::vector<PhMesh3d::PhSubMesh3d> ranges;
  for (const auto &range : source.ranges) {
    const uint32_t *in = source.indices.data() + range.firstIndex;
    std::vector<uint32_t> out(range.indexCount);
    const size_t enough =
        static_cast<size_t>(static_cast<double>(range.indexCount / 3) *
                            std::clamp(keep, 0.0f, 1.0f)) *
        3;
    float achieved = 0.0f;
    const size_t count =
        textured ? meshopt_simplifyWithAttributes(
                       out.data(), in, range.indexCount, weldedPositions.data(),
                       unique, 12, weldedUvs.data(), 8, uvWeights, 2, nullptr,
                       enough, error, options, &achieved)
                 : meshopt_simplify(out.data(), in, range.indexCount,
                                    weldedPositions.data(), unique, 12, enough,
                                    error, options, &achieved);
    const uint32_t first = static_cast<uint32_t>(indices.size());
    for (size_t i = 0; i + 2 < count; i += 3) {
      // Where a fan of slivers meets on a curved surface (a sphere's pole)
      // the simplifier can fold a triangle over or stand it on edge; it then
      // faces against, or across, the surface it stands for. Better a pinhole
      // than a dark patch. A true edge's faces lean at most 60 degrees off
      // what its corners face together (a cube's corner), well inside this.
      // One left with no area faces nowhere, and draws nothing either.
      constexpr float kFolded = 0.2f;
      const PhVector3f around = facing[pointOf[out[i]]] +
                                facing[pointOf[out[i + 1]]] +
                                facing[pointOf[out[i + 2]]];
      const PhVector3f cross = crossOf(&out[i]);
      if (cross.lengthSquared() == 0.0f ||
          cross.dot(around) < kFolded * cross.length() * around.length())
        continue;
      indices.insert(indices.end(), out.begin() + i, out.begin() + i + 3);
    }
    if (indices.size() == first)
      continue; // a part smaller than the error: gone
    ranges.push_back({first, static_cast<uint32_t>(indices.size()) - first, 0,
                      range.materialSlotIndex});
  }
  if (indices.empty() || indices.size() >= originalIndexCount)
    return mesh;

  // Normals again, smooth across edges that bend less than the crease and
  // sharp across the rest, the faces around a point found by position. Which
  // way a face's winding points is the mesh's own convention (the engine is
  // left handed), so it is read off the normals the mesh came with rather
  // than assumed.
  std::vector<float> normals(indices.size() * 3);
  meshopt_generateNormals(normals.data(), indices.data(), indices.size(),
                          weldedPositions.data(), unique, 12,
                          creaseDegrees * std::numbers::pi_v<float> / 180.0f);
  const std::vector<uint32_t> original = trianglesOf(*mesh).indices;
  float agreement = 0.0f;
  for (size_t c = 0; c + 2 < original.size(); c += 3) {
    const PhVector3f &a = vertices[original[c]].position;
    const PhVector3f cross = (vertices[original[c + 1]].position - a)
                                 .cross(vertices[original[c + 2]].position - a);
    agreement += cross.dot(vertices[original[c]].normal +
                           vertices[original[c + 1]].normal +
                           vertices[original[c + 2]].normal);
  }
  const float winding = agreement < 0.0f ? -1.0f : 1.0f;

  // Where the surface is smooth, the way it faces is read off all of it: the
  // simplifier only took points away, so the dense surface around a kept
  // point is still the truth, and the coarse triangles left there are an
  // estimate -- at a sphere's pole, slivers leaning up to 60 degrees. Across a
  // crease the made normal stays.
  const auto drawnNormal = [&](uint32_t v, const PhVector3f &made) {
    const uint32_t point = pointOf[v];
    const PhVector3f &around = facing[point];
    if (!smoothAt[point] || around.lengthSquared() == 0.0f)
      return made;
    return (around * winding).normalized();
  };

  // One output vertex per welded vertex and normal it is drawn with.
  struct Key {
    uint32_t vertex;
    int16_t x, y, z;
    bool operator==(const Key &) const = default;
  };
  struct KeyHash {
    size_t operator()(const Key &k) const {
      return (static_cast<size_t>(k.vertex) * 0x9E3779B97F4A7C15ull) ^
             (static_cast<size_t>(static_cast<uint16_t>(k.x)) << 32) ^
             (static_cast<size_t>(static_cast<uint16_t>(k.y)) << 16) ^
             static_cast<uint16_t>(k.z);
    }
  };
  std::unordered_map<Key, uint32_t, KeyHash> outputOf;
  std::vector<PhMesh3d::Vertex> outVertices;
  std::vector<uint32_t> outIndices(indices.size());
  for (size_t c = 0; c < indices.size(); ++c) {
    const uint32_t v = indices[c];
    const PhVector3f normal = drawnNormal(
        v, PhVector3f(normals[c * 3], normals[c * 3 + 1], normals[c * 3 + 2]) *
               winding);
    const Key key{v, static_cast<int16_t>(std::lround(normal.x() * 32767.0f)),
                  static_cast<int16_t>(std::lround(normal.y() * 32767.0f)),
                  static_cast<int16_t>(std::lround(normal.z() * 32767.0f))};
    auto [it, added] =
        outputOf.try_emplace(key, static_cast<uint32_t>(outVertices.size()));
    if (added)
      outVertices.push_back(
          {cornerAt(v), normal,
           PhColor(weldedColors[v * 4], weldedColors[v * 4 + 1],
                   weldedColors[v * 4 + 2], weldedColors[v * 4 + 3]),
           PhVector2f(weldedUvs[v * 2], weldedUvs[v * 2 + 1])});
    outIndices[c] = it->second;
  }

  auto result = std::make_shared<PhMesh3d>();
  result->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(outVertices.data()),
                  outVertices.size() * sizeof(PhMesh3d::Vertex)),
      static_cast<uint32_t>(outVertices.size()));
  result->setIndexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(outIndices.data()),
                  outIndices.size() * sizeof(uint32_t)),
      static_cast<uint32_t>(outIndices.size()));
  for (const auto &range : ranges)
    result->addSubMesh(range);
  return result;
}
