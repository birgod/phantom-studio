#pragma once

#include "core/PhMesh3d.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;

// One mesh round all the particles of a liquid (PhParticleSettings::
// liquidSurface), made on the GPU, which alone knows how many faces it has.
// Its texture coordinates are x and z of where a vertex is, in metres; the same
// particles give the same mesh, face by face.
//
// Only where particles are does it take memory and time, so they may be far
// apart: within 256 times the spacing of `about`, each way, at a detail of 0.5.
class PH_API PhLiquidSurface {
public:
  struct Making {
    PhGpuBuffer *points = nullptr; // PhGpuPoint, those not shown among them
    uint32_t count = 0;
    uint32_t room = 0; // as many are expected, for no buffer to grow each time
    float spacing = 0.05f; // of particles at rest
    float detail = 0.5f;   // how large a cell is, of that
    int smoothing = 2;     // how many times it is evened out
    PhVector3f about{0.0f, 0.0f, 0.0f};
  };
  static constexpr float LeastDetail = 0.3f;
  static constexpr float MostDetail = 1.0f;
  static constexpr int MostSmoothing = 8;

  PhLiquidSurface();
  ~PhLiquidSurface();

  PhLiquidSurface(const PhLiquidSurface &) = delete;
  PhLiquidSurface &operator=(const PhLiquidSurface &) = delete;

  // Outside any pass. False when the GPU would not, and then there is none.
  bool make(PhGpuCommandBuffer &commands, const Making &making);
  // What was made last, nothing before that. ⚠️ Of this one's buffers: to be
  // drawn while it lives.
  PhMesh3dResource::View mesh() const;
  // There was more of it than there is room for, some moments ago: it has
  // holes.
  bool isOverflowing() const;

  // ⚠️ Waits for the GPU: for tests and diagnosis. Four for each face, in turn
  // round it.
  std::vector<PhMesh3d::Vertex> read() const;

  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
