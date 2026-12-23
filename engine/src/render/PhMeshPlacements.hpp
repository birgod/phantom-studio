#pragma once

#include <cstdint>

class PhGpuBuffer;

// Many copies of a mesh, each where a compute shader says: what a draw of all
// of them at once reads (shader/placements.hlsli).
struct PhMeshPlacements {
  // Bytes each: three rows of the matrix that takes the mesh into the world,
  // and the colour that multiplies its own, as linear light.
  static constexpr uint32_t Stride = 64;

  PhGpuBuffer *buffer = nullptr;
  uint32_t count = 0;
  // PhGpuSort's pairs, the second of each one of them: in which order they are
  // drawn. As they lie in the buffer without it.
  PhGpuBuffer *order = nullptr;

  explicit operator bool() const { return buffer && count > 0; }
};
