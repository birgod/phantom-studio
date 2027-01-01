#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhWaterRipples;
class PhWaterWaves;

// The mesh of a water surface, made anew by the GPU for each view: a grid as
// fine by the camera as it is worth and wider away from it, so that a sea as
// far as the eye reaches takes no more than a pool.
class PH_API PhWaterMesh {
public:
  static constexpr uint32_t LeastCells = 16;
  static constexpr uint32_t MostCells = 1024;

  // How the corners lie along a side: see water_mesh.comp.hlsl's placeOf().
  struct Along {
    float at = 0.0f;     // where they are the closest
    float corner = 0.0f; // which one is there, or between which
    float apart = 1.0f;  // there
    float wider = 0.0f;  // how much further, a corner
  };
  // `cells` over a side of `side` metres round 0, as close as `apart` at `at`.
  static Along along(float side, uint32_t cells, float at, float apart);
  static float placeOf(const Along &along, float corner);

  // `eye`: the camera in the water's own space. Either may be null, for none.
  // Outside any pass. False when the GPU would not.
  bool make(PhGpuCommandBuffer &commands, const PhVector2f &size,
            uint32_t cells, const PhVector3f &eye, const PhWaterWaves *waves,
            const PhWaterRipples *ripples);
  // Empty before that.
  PhMesh3dResource::View view() const;
  // For tests: along x first. Waits for the GPU.
  std::vector<PhMesh3d::Vertex> read() const;
  uint32_t corners() const { return _cells + 1; }
  void release();

  PhWaterMesh();
  ~PhWaterMesh();

private:
  uint32_t _cells = 0;
  bool _isMade = false;
  std::unique_ptr<PhGpuBuffer> _vertices, _indices, _arguments;
};
