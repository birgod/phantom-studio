#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhColor.hpp"
#include "math/PhAABB.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// CPU-side mesh geometry: interleaved vertices, 32-bit indices and sub-mesh
// ranges, read as triangles or as line segments. GPU-free, so it can be
// generated, processed and passed between graph nodes / plugins as
// shared_ptr<const PhMesh3d>. The GPU upload and resource lifecycle live in
// PhMesh3dResource, mirroring the PhImage / PhImageTextureResource and
// PhPointCloud / PhPointCloudResource split.
class PH_API PhMesh3d {
public:
  // Interleaved, which is one of the ways they lie on the GPU, too
  // (PhMeshVertexLayout).
  struct Vertex {
    PhVector3f position; // offset 0, 12 bytes
    PhVector3f normal;   // offset 12, 12 bytes
    PhColor color;       // offset 24, 16 bytes
    PhVector2f texCoord; // offset 40, 8 bytes
  };

  struct PhSubMesh3d {
    uint32_t firstIndex = 0;
    uint32_t indexCount = 0;
    int32_t vertexOffset = 0;
    uint32_t materialSlotIndex = 0;
  };

  // How the indices group: three per triangle, or two per line segment. A
  // property of the whole mesh, since one draw has one topology.
  //
  // Lines are for geometry that has no surface -- a CAD drawing, a path. They
  // carry no normals, so they are never lit, cast no shadows and receive no
  // projection; everything that reads a mesh as surfaces has to ask first.
  enum class Topology : uint8_t { Triangles, Lines };

  // How a skinned mesh's vertex follows its skin's joints (PhSkinComponent3d):
  // four joints, indices into the skin, and their weights, summing to one.
  // Not part of the GPU layout -- skinning deforms the vertices themselves.
  struct Influence {
    std::array<uint16_t, 4> joints{0, 0, 0, 0};
    PhVector4f weights{1.0f, 0.0f, 0.0f, 0.0f};
  };

  // A blend shape: every vertex moved by an offset -- its position, and its
  // normal when the target says -- as far as the target's weight
  // (PhMorphTargetsComponent3d), `weight` until told otherwise. Not part of
  // the GPU layout either.
  struct MorphTarget {
    std::string name;
    std::vector<PhVector3f> positions;
    std::vector<PhVector3f> normals; // empty: the normals stay
    float weight = 0.0f;
  };

private:
  PhByteArray _vertexData;
  PhByteArray _indexData;
  uint32_t _vertexCount = 0;
  uint32_t _indexCount = 0;
  Topology _topology = Topology::Triangles;
  std::vector<PhSubMesh3d> _subMeshes;
  std::vector<PhVector2f> _secondTexCoords;
  std::vector<Influence> _influences;
  std::vector<MorphTarget> _morphTargets;

  mutable PhAABB _localBounds;
  mutable bool _localBoundsValid = false;

public:
  PhMesh3d() = default;

  void clear();
  bool isValid() const { return _vertexCount > 0; }

  // Vertex data is a byte array of `count` interleaved Vertex records.
  void setVertexData(PhByteArray data, uint32_t count);
  // Index data is a byte array of `count` uint32_t indices.
  void setIndexData(PhByteArray data, uint32_t count);

  const PhByteArray &vertexData() const { return _vertexData; }
  // The same bytes as records.
  std::span<const Vertex> vertices() const {
    return {reinterpret_cast<const Vertex *>(_vertexData.data()), _vertexCount};
  }
  const PhByteArray &indexData() const { return _indexData; }
  uint32_t vertexCount() const { return _vertexCount; }
  uint32_t indexCount() const { return _indexCount; }

  Topology topology() const { return _topology; }
  void setTopology(Topology topology) { _topology = topology; }

  // A further set of texture coordinates, for the maps that lie by it
  // (PhUvPlacement::uvSet): one per vertex, or none, as most meshes have it.
  // What makes another mesh of this one (a cut, a simplification) leaves it
  // out; what only moves its vertices keeps it.
  void setSecondTexCoords(std::vector<PhVector2f> texCoords) {
    _secondTexCoords = std::move(texCoords);
  }
  const std::vector<PhVector2f> &secondTexCoords() const {
    return _secondTexCoords;
  }
  bool hasSecondTexCoords() const {
    return !_secondTexCoords.empty() && _secondTexCoords.size() == _vertexCount;
  }

  // One per vertex, or none when the mesh is not skinned.
  void setInfluences(std::vector<Influence> influences) {
    _influences = std::move(influences);
  }
  const std::vector<Influence> &influences() const { return _influences; }
  bool isSkinned() const {
    return !_influences.empty() && _influences.size() == _vertexCount;
  }

  // Each with one offset per vertex.
  void setMorphTargets(std::vector<MorphTarget> targets) {
    _morphTargets = std::move(targets);
  }
  const std::vector<MorphTarget> &morphTargets() const { return _morphTargets; }

  // Whether it is the other to the last bit, in all that it holds.
  bool isSameAs(const PhMesh3d &other) const;

  void addSubMesh(PhSubMesh3d subMesh);
  const std::vector<PhSubMesh3d> &subMeshes() const { return _subMeshes; }
  void clearSubMeshes();

  // Local-space axis-aligned bounds, computed lazily from the vertex data and
  // cached (invalidated on setVertexData). Used for ray-pick broad-phase.
  const PhAABB &localBounds() const;
};
