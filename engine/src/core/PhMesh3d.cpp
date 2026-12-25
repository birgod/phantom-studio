#include "core/PhMesh3d.hpp"

#include "reflection/PhReflection.hpp"

#include <algorithm>

void PhMesh3d::clear() {
  _vertexData.clear();
  _indexData.clear();
  _vertexCount = 0;
  _indexCount = 0;
  _topology = Topology::Triangles;
  _subMeshes.clear();
  _secondTexCoords.clear();
  _influences.clear();
  _localBoundsValid = false;
}

void PhMesh3d::setVertexData(PhByteArray data, uint32_t count) {
  _vertexData = std::move(data);
  _vertexCount = count;
  _localBoundsValid = false;
}

void PhMesh3d::setIndexData(PhByteArray data, uint32_t count) {
  _indexData = std::move(data);
  _indexCount = count;
}

void PhMesh3d::addSubMesh(PhSubMesh3d subMesh) {
  _subMeshes.push_back(subMesh);
}

void PhMesh3d::clearSubMeshes() { _subMeshes.clear(); }

const PhAABB &PhMesh3d::localBounds() const {
  if (!_localBoundsValid) {
    _localBounds = PhAABB{};
    const uint8_t *bytes = _vertexData.data();
    const size_t stride = sizeof(Vertex);
    if (bytes && _vertexData.size() >= stride) {
      const uint32_t count = std::min<uint32_t>(
          _vertexCount, static_cast<uint32_t>(_vertexData.size() / stride));
      for (uint32_t i = 0; i < count; ++i)
        _localBounds.expand(
            reinterpret_cast<const Vertex *>(bytes + i * stride)->position);
    }
    _localBoundsValid = true;
  }
  return _localBounds;
}

PH_REGISTRATION {
  PhEnum<PhMesh3d::Topology>("MeshTopology")
      .module("Core")
      .value("Triangles", PhMesh3d::Topology::Triangles)
      .value("Lines", PhMesh3d::Topology::Lines);
}
