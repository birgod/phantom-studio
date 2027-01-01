#include "codec/3d/PhDecodedMesh.hpp"

#include "core/PhByteArray.hpp"
#include "core/PhMesh3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

PhColor phColorAsSeen(const PhColor &light) {
  const auto seen = [](float value) {
    return std::pow(std::max(value, 0.0f), 1.0f / 2.2f);
  };
  return PhColor(seen(light.r), seen(light.g), seen(light.b), light.a);
}

PhUvPlacement phDecodedMeshPlacement(const Ph3dDecodeMaterial &worn) {
  const auto own = std::ranges::find(worn.mapPlacements, PhPbrMap::BaseColor,
                                     &PhMapPlacement::map);
  return own != worn.mapPlacements.end() ? own->placement : worn.placement;
}

std::shared_ptr<PhMesh3d>
phMeshFromDecoded(const Ph3dDecodeMesh &decoded,
                  const std::optional<PhUvPlacement> &unlit) {
  const bool lines = decoded.topology == Ph3dDecodeTopology::Lines;
  auto meshData = std::make_shared<PhMesh3d>();
  meshData->setTopology(lines ? PhMesh3d::Topology::Lines
                              : PhMesh3d::Topology::Triangles);
  uint32_t vertexCount = static_cast<uint32_t>(decoded.vertices.size());
  // Both have the same in the same order.
  using From = Ph3dDecodeVertex;
  using To = PhMesh3d::Vertex;
  static_assert(sizeof(From) == sizeof(To) &&
                offsetof(From, position) == offsetof(To, position) &&
                offsetof(From, normal) == offsetof(To, normal) &&
                offsetof(From, color) == offsetof(To, color) &&
                offsetof(From, texCoord) == offsetof(To, texCoord));
  PhByteArray vertexData(
      reinterpret_cast<const uint8_t *>(decoded.vertices.data()),
      vertexCount * sizeof(To));
  if (unlit) {
    const PhUvPlacement &placement = *unlit;
    const bool second =
        placement.uvSet == 1 && decoded.secondTexCoords.size() == vertexCount;
    for (uint32_t i = 0; i < vertexCount; ++i) {
      uint8_t *const vertex = vertexData.data() + i * sizeof(To);
      const PhColor color = phColorAsSeen(decoded.vertices[i].color);
      std::memcpy(vertex + offsetof(To, color), &color, sizeof(color));
      const PhVector2f uv = placement.at(second ? decoded.secondTexCoords[i]
                                                : decoded.vertices[i].texCoord);
      std::memcpy(vertex + offsetof(To, texCoord), &uv, sizeof(uv));
    }
  }
  meshData->setVertexData(std::move(vertexData), vertexCount);
  if (decoded.secondTexCoords.size() == vertexCount)
    meshData->setSecondTexCoords(decoded.secondTexCoords);
  if (decoded.joints.size() == vertexCount &&
      decoded.weights.size() == vertexCount) {
    std::vector<PhMesh3d::Influence> influences(vertexCount);
    for (uint32_t i = 0; i < vertexCount; ++i)
      influences[i] = {decoded.joints[i], decoded.weights[i]};
    meshData->setInfluences(std::move(influences));
  }
  std::vector<PhMesh3d::MorphTarget> targets;
  for (const auto &target : decoded.morphTargets)
    if (target.positions.size() == vertexCount)
      targets.push_back({target.name, target.positions,
                         target.normals.size() == vertexCount
                             ? target.normals
                             : std::vector<PhVector3f>{},
                         target.weight});
  meshData->setMorphTargets(std::move(targets));

  uint32_t indexCount = static_cast<uint32_t>(decoded.indices.size());
  if (indexCount > 0) {
    PhByteArray indexData(
        reinterpret_cast<const uint8_t *>(decoded.indices.data()),
        indexCount * sizeof(uint32_t));
    meshData->setIndexData(std::move(indexData), indexCount);
  }

  return meshData;
}
