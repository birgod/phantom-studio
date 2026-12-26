#include "codec/3d/PhModelBounds.hpp"

#include "codec/3d/Ph3dCodec.hpp"

#include <cstddef>
#include <vector>

namespace {

void expandBy(PhAABB &bounds, const Eigen::Vector3f &point) {
  if (point.allFinite())
    bounds.expand(PhVector3f(point));
}

void expandBy(PhAABB &bounds, const Ph3dDecodeMesh &mesh,
              const Eigen::Matrix4f &at) {
  for (const auto &vertex : mesh.vertices)
    expandBy(bounds,
             (at * vertex.position.toEigen().homogeneous()).head<3>().eval());
}

// The joints alone say where a skinned mesh is, not the node that draws it.
void expandBySkinned(PhAABB &bounds, const Ph3dDecodeMesh &mesh,
                     const std::vector<Eigen::Matrix4f> &joints) {
  for (size_t v = 0; v < mesh.vertices.size(); ++v) {
    Eigen::Matrix4f at = Eigen::Matrix4f::Zero();
    float sum = 0.0f;
    for (int i = 0; i < 4; ++i) {
      const float weight = mesh.weights[v].toEigen()[i];
      if (weight <= 0.0f || mesh.joints[v][i] >= joints.size())
        continue;
      at += weight * joints[mesh.joints[v][i]];
      sum += weight;
    }
    if (sum > 0.0f)
      expandBy(bounds,
               (at / sum * mesh.vertices[v].position.toEigen().homogeneous())
                   .head<3>()
                   .eval());
  }
}

} // namespace

PhAABB ph3dBounds(const Ph3dDecodeResult &result) {
  PhAABB bounds;
  if (result.nodes.empty()) {
    for (const Ph3dDecodePrimitive &primitive : result.primitives)
      expandBy(bounds, primitive.mesh, Eigen::Matrix4f::Identity());
    return bounds;
  }

  const std::vector<Eigen::Matrix4f> world = ph3dWorldMatrices(result.nodes);
  std::vector<std::vector<Eigen::Matrix4f>> skins(result.skins.size());
  for (size_t s = 0; s < result.skins.size(); ++s) {
    const Ph3dDecodeSkin &skin = result.skins[s];
    for (size_t j = 0; j < skin.joints.size(); ++j) {
      const int node = skin.joints[j];
      Eigen::Matrix4f at = node >= 0 && static_cast<size_t>(node) < world.size()
                               ? world[node]
                               : Eigen::Matrix4f::Identity();
      if (j < skin.inverseBindMatrices.size())
        at = at * skin.inverseBindMatrices[j].toEigen();
      skins[s].push_back(at);
    }
  }

  for (size_t i = 0; i < result.nodes.size(); ++i) {
    const Ph3dDecodeNode &node = result.nodes[i];
    for (const int index : node.primitives) {
      if (index < 0 || static_cast<size_t>(index) >= result.primitives.size())
        continue;
      const Ph3dDecodeMesh &mesh = result.primitives[index].mesh;
      const size_t count = mesh.vertices.size();
      if (node.skin >= 0 && static_cast<size_t>(node.skin) < skins.size() &&
          mesh.joints.size() == count && mesh.weights.size() == count) {
        expandBySkinned(bounds, mesh, skins[node.skin]);
        continue;
      }
      if (node.copies < 0 ||
          static_cast<size_t>(node.copies) >= result.copies.size()) {
        expandBy(bounds, mesh, world[i]);
        continue;
      }
      const Ph3dDecodeCopies &copies = result.copies[node.copies];
      for (size_t c = 0; c < copies.positions.size(); ++c)
        expandBy(bounds, mesh, world[i] * ph3dCopyMatrix(copies, c));
    }
  }
  return bounds;
}
