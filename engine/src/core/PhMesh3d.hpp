#pragma once

#include "PhAABB.hpp"
#include "PhApi.hpp"
#include "PhByteArray.hpp"
#include "PhColor.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <vector>

// CPU-side mesh geometry: interleaved vertices, 32-bit indices and sub-mesh
// ranges, read as triangles or as line segments. GPU-free, so it can be generated, processed and passed
// between graph nodes / plugins as shared_ptr<const PhMesh3d>. The GPU upload
// and resource lifecycle live in PhMesh3dResource, mirroring the
// PhImage / PhImageTextureResource and PhPointCloud / PhPointCloudResource split.
class PH_API PhMesh3d {
public:
  // Interleaved vertex layout, uploaded to the GPU as-is.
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

private:
  PhByteArray _vertexData;
  PhByteArray _indexData;
  uint32_t _vertexCount = 0;
  uint32_t _indexCount = 0;
  Topology _topology = Topology::Triangles;
  std::vector<PhSubMesh3d> _subMeshes;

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

  const PhByteArray &getVertexData() const { return _vertexData; }
  const PhByteArray &getIndexData() const { return _indexData; }
  uint32_t getVertexCount() const { return _vertexCount; }
  uint32_t getIndexCount() const { return _indexCount; }

  Topology getTopology() const { return _topology; }
  void setTopology(Topology topology) { _topology = topology; }

  void addSubMesh(PhSubMesh3d subMesh);
  const std::vector<PhSubMesh3d> &getSubMeshes() const { return _subMeshes; }
  void clearSubMeshes();

  // Local-space axis-aligned bounds, computed lazily from the vertex data and
  // cached (invalidated on setVertexData). Used for ray-pick broad-phase.
  const PhAABB &getLocalBounds() const;
};
