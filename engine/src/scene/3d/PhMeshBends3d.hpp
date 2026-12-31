#pragma once

#include "resource/3d/PhMesh3dResource.hpp"

#include <cstdint>
#include <memory>
#include <span>

class PhGpuBuffer;

// What moves the vertices of a scene's meshes on the GPU in a step, sent in one
// go: a submission takes about a tenth of a millisecond, whatever it does, and
// a figure in eight parts would take sixteen of them.
//
// ⚠️ Whoever has the GPU read such a mesh has it sent first
// (PhMeshComponent3d::renderMesh does), and the scene sends the rest once all
// have moved. On the scene's thread, under the render lock.
class PhMeshBends3d {
public:
  // As skinning.comp.hlsl reads one.
  struct Joint {
    float matrix[16]; // from the bind pose, by columns
    float real[4];    // its turn and move, a unit dual quaternion
    float dual[4];
    float scale[12]; // what is left, by columns, each padded to four
  };
  static_assert(sizeof(Joint) == 144);

  struct Bend {
    std::shared_ptr<PhGpuBuffer> vertices; // PhMesh3d::Vertex, as they rest
    std::shared_ptr<PhGpuBuffer> influences;
    PhMesh3dResource::View into; // isGpuWritten()
    uint32_t vertexCount = 0;
    bool byDualQuaternions = false;
  };

  PhMeshBends3d();
  ~PhMeshBends3d();
  PhMeshBends3d(const PhMeshBends3d &) = delete;
  PhMeshBends3d &operator=(const PhMeshBends3d &) = delete;

  // Each is copied, and false where there is nothing to do it with. What is
  // uploaded is there before anything bends.
  bool upload(std::shared_ptr<PhGpuBuffer> buffer,
              std::span<const uint8_t> data);
  bool upload(const PhMesh3dResource::View &into,
              std::span<const uint8_t> vertices);
  bool bend(Bend bend, std::span<const Joint> joints);

  // Without waiting for the GPU.
  void send();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};