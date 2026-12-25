#include "render/PhMeshSurfaceTable.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhMesh3d.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace {

struct Triangle {
  uint32_t corners[3];
  uint32_t upTo;
};
static_assert(sizeof(Triangle) == 16);

// And twice the area of them all.
std::vector<Triangle> trianglesOf(const PhMesh3d &mesh, double &area) {
  std::vector<Triangle> triangles;
  if (mesh.topology() != PhMesh3d::Topology::Triangles)
    return triangles;
  const auto vertices = mesh.vertices();
  const auto *indices =
      reinterpret_cast<const uint32_t *>(mesh.indexData().data());
  std::vector<double> upTo;
  const auto add = [&](uint32_t first, uint32_t count, int64_t offset) {
    const uint64_t end =
        std::min<uint64_t>(uint64_t(first) + count, mesh.indexCount());
    for (uint64_t i = first; i + 3 <= end; i += 3) {
      Triangle triangle{};
      bool whole = true;
      for (int k = 0; k < 3; ++k) {
        const int64_t vertex = int64_t(indices[i + k]) + offset;
        whole = whole && vertex >= 0 && vertex < int64_t(vertices.size());
        triangle.corners[k] = static_cast<uint32_t>(vertex);
      }
      if (!whole)
        continue;
      const Eigen::Vector3d a =
          vertices[triangle.corners[0]].position.toEigen().cast<double>();
      const Eigen::Vector3d b =
          vertices[triangle.corners[1]].position.toEigen().cast<double>();
      const Eigen::Vector3d c =
          vertices[triangle.corners[2]].position.toEigen().cast<double>();
      const double size = (b - a).cross(c - a).norm();
      if (!(size > 0.0) || !std::isfinite(size))
        continue;
      area += size;
      upTo.push_back(area);
      triangles.push_back(triangle);
    }
  };
  if (mesh.subMeshes().empty())
    add(0, mesh.indexCount(), 0);
  for (const auto &part : mesh.subMeshes())
    add(part.firstIndex, part.indexCount, part.vertexOffset);
  for (size_t i = 0; i < triangles.size(); ++i)
    triangles[i].upTo =
        static_cast<uint32_t>(std::min(upTo[i] / area, 1.0) * 4294967295.0);
  return triangles;
}

} // namespace

struct PhMeshSurfaceTable::Impl {
  std::shared_ptr<const PhMesh3d> mesh;
  std::unique_ptr<PhGpuBuffer> buffer;
  uint32_t count = 0;
  float area = 0.0f;
};

PhMeshSurfaceTable::PhMeshSurfaceTable() : _impl(std::make_unique<Impl>()) {}
PhMeshSurfaceTable::~PhMeshSurfaceTable() = default;

bool PhMeshSurfaceTable::update(const std::shared_ptr<const PhMesh3d> &mesh) {
  if (mesh && mesh == _impl->mesh)
    return _impl->count > 0;
  *_impl = {};
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!mesh || !server || !server->device())
    return false;
  double twice = 0.0;
  const std::vector<Triangle> triangles = trianglesOf(*mesh, twice);
  if (!triangles.empty()) {
    const PhByteArray bytes(reinterpret_cast<const uint8_t *>(triangles.data()),
                            triangles.size() * sizeof(Triangle));
    auto made = server->device()->newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setSize(static_cast<uint32_t>(bytes.size()));
    if (!made->create() || !made->update(bytes))
      return false;
    _impl->buffer = std::move(made);
    _impl->count = static_cast<uint32_t>(triangles.size());
    _impl->area = static_cast<float>(twice * 0.5);
  }
  _impl->mesh = mesh;
  return _impl->count > 0;
}

PhGpuBuffer *PhMeshSurfaceTable::buffer() const { return _impl->buffer.get(); }
uint32_t PhMeshSurfaceTable::triangleCount() const { return _impl->count; }
float PhMeshSurfaceTable::area() const { return _impl->area; }
