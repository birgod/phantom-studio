#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshPlacements.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <cstdint>
#include <memory>

class PhGpuBuffer;
class PhGpuCommandBuffer;

// Where a thing was at the last two moments it was drawn at.
class PH_API PhMotionTrack {
public:
  // It is at `now`. True when it was elsewhere at `before`, the moment drawn
  // before this one. As often as wanted for one moment.
  bool step(double time, double before, const PhMatrix4f &now);
  const PhMatrix4f &previous() const { return _previous; }

private:
  double _time = 0.0;
  PhMatrix4f _now = PhMatrix4f::Identity();
  double _previousTime = 0.0;
  PhMatrix4f _previous = PhMatrix4f::Identity();
  bool _isKnown = false;
  bool _hasPrevious = false;
};

// The same of the copies of a mesh. ⚠️ It keeps them on the GPU, twice.
class PH_API PhPlacementTrack {
public:
  PhPlacementTrack();
  ~PhPlacementTrack();

  PhPlacementTrack(const PhPlacementTrack &) = delete;
  PhPlacementTrack &operator=(const PhPlacementTrack &) = delete;

  // As PhMotionTrack's, outside of any pass. `version` is another whenever
  // `now` may be. `gone` counts on, of `ring`, with each one that goes from the
  // front of them (PhParticleSystem::slots); neither where none does.
  bool step(PhGpuCommandBuffer &commands, double time, double before,
            const PhMeshPlacements &now, uint64_t version, uint32_t gone = 0,
            uint32_t ring = 0);
  // Where they were, and which of those the first of them now is.
  PhMeshPlacements previous() const;
  uint32_t shift() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// A view and what it was before.
struct PhMotionView {
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  PhMatrix4f previous = PhMatrix4f::Identity();
  PhVector3f eye{0.0f, 0.0f, 0.0f};
  PhVector3f ahead{0.0f, 0.0f, 1.0f}; // the way metres are along
};

// What phDrawMeshMotion draws into, with a D32F depth.
inline constexpr PhGpuTextureFormat PhMotionFormat =
    PhGpuTextureFormat::RGBA16F;

// How far each point of a mesh came in the picture, into the pass that is open.
// Lines and points have none. ⚠️ Holes and moved vertices of a material are not
// in it: such a point is told by its distance, which is another's.
PH_API void phDrawMeshMotion(PhGpuCommandBuffer &commands,
                             const PhMesh3dResource::View &mesh,
                             const PhMotionView &view, const PhMatrix4f &model,
                             const PhMatrix4f &previousModel);
// All the copies `placements` says at once.
PH_API void phDrawMeshMotion(PhGpuCommandBuffer &commands,
                             const PhMesh3dResource::View &mesh,
                             const PhMotionView &view,
                             const PhMeshPlacements &placements,
                             const PhPlacementTrack &track);
