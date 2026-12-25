#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

class PhGpuBuffer;
class PhMesh3d;

// A mesh's triangles on the GPU as a shader draws one at random, each as often
// as it is large: 16 bytes a triangle, its three vertices and the share of the
// whole area up to and with it, of 2^32. Where the vertices are is read from
// the vertex buffer, so a mesh bent on the GPU is drawn from as it is bent, by
// the areas it has at rest.
class PH_API PhMeshSurfaceTable {
public:
  PhMeshSurfaceTable();
  ~PhMeshSurfaceTable();

  PhMeshSurfaceTable(const PhMeshSurfaceTable &) = delete;
  PhMeshSurfaceTable &operator=(const PhMeshSurfaceTable &) = delete;

  // The table of `mesh`, made when it is another one than last time. False
  // for one without a surface, and without a GPU.
  bool update(const std::shared_ptr<const PhMesh3d> &mesh);

  PhGpuBuffer *buffer() const;
  uint32_t triangleCount() const;
  // Of all of them, in the mesh's own units.
  float area() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
