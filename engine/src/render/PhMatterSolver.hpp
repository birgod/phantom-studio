#pragma once

#include "render/PhParticleSettings.hpp"

#include <array>
#include <cstdint>
#include <memory>

#include <Eigen/Core>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuDevice;

// Moves the particles of a PhParticleSystem as the sand, snow, mud or jelly
// they are (PhParticleSettings::matter), on the GPU, after each step has told
// how fast they would go by themselves (particle_matter.comp.hlsl).
class PhMatterSolver {
public:
  PhMatterSolver();
  ~PhMatterSolver();
  PhMatterSolver(const PhMatterSolver &) = delete;
  PhMatterSolver &operator=(const PhMatterSolver &) = delete;

  // particle_matter.comp.hlsl's Params.
  struct Uniform {
    uint32_t range[4]{};
    uint32_t sizes[4]{};
    float lengths[4]{};
    float timing[4]{};
    float strength[4]{};
    float giving[4]{};
    float meeting[4]{};
    uint32_t trail[4]{};
    int32_t about[4]{};
  };
  static_assert(sizeof(Uniform) == 144);

  // A step, as it was decided.
  struct Step {
    Uniform uniform;
    // Where in the colliders' frame it begins, and how much of that goes by a
    // second.
    float from = 0.0f;
    float pace = 0.0f;
    int parts = 1;
  };
  // Of what the settings make of it: the grid, the matter, and how many parts
  // the step is in. `metres`: how many one of the space's own is. The
  // particles and what they run into are left to fill in.
  static Step stepOf(const PhParticleSettings &settings, double seconds,
                     float metres, const Eigen::Vector3f &about);

  // From one of the grid's nodes to the next.
  static float nodeOf(const Step &step) { return step.uniform.lengths[0]; }

  struct Buffers {
    PhGpuBuffer *particles = nullptr;
    PhGpuBuffer *trails = nullptr;
    PhGpuBuffer *notes = nullptr; // particle_notes.hlsli
    PhGpuBuffer *colliders = nullptr;
    PhGpuBuffer *fields = nullptr;
    PhGpuBuffer *overLife = nullptr;
    // PhPointGrid's points, of cubes about nodeOf() wide: which are near one
    // another.
    PhGpuBuffer *order = nullptr;
  };
  // False when the GPU would not.
  bool run(PhGpuDevice &device, PhGpuCommandBuffer &commands, const Step &step,
           const Buffers &buffers);

private:
  bool prepare(PhGpuDevice &device, PhGpuCommandBuffer &commands,
               uint32_t slots);

  std::unique_ptr<PhGpuBuffer> _matter;
  // By turns.
  std::array<std::unique_ptr<PhGpuBuffer>, 2> _nodes;
  std::array<std::unique_ptr<PhGpuBuffer>, 2> _tables;
  std::array<std::unique_ptr<PhGpuBuffer>, 2> _lists;
  // How many blocks a grid has, as the arguments of a dispatch. One is set
  // back two parts before it is used again.
  std::array<std::unique_ptr<PhGpuBuffer>, 3> _counts;
  uint32_t _entries = 0;
  uint64_t _part = 0; // of all there were
  bool _isClean = false;
};
