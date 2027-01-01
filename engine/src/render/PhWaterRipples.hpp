#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhGpuPoints.hpp"
#include "render/PhParticleSystem.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuTexture;
class PhWaterWaves;

// The ripples of a water surface: a grid of heights that goes on by the wave
// equation in steps of a sixtieth of a second, pushed about by what goes in and
// out of it. In the water's own space, in metres: x and z along it from its
// middle, y up from where it stands when still. They lie on top of the wind's
// waves (PhWaterWaves), over which they do not go: both just add up.
//
// All of it is on the GPU, so what comes of it is not known here.
class PH_API PhWaterRipples {
public:
  static constexpr double Step = 1.0 / 60.0;
  static constexpr uint32_t MostCells = 1024; // along a side
  static constexpr size_t MostDrops = 32;     // a step

  struct Settings {
    PhVector2f size{10.0f, 10.0f};
    float cellSize = 0.04f;
    float speed = 1.2f;    // metres a second a ripple goes
    float settling = 0.5f; // how much of it is gone a second
    bool closed = true;    // it is thrown back by the edges
    float strength = 1.0f; // of what goes in
    float rain = 0.0f;     // drops a second on a square metre
    float rainSize = 0.03f;
    float foamLife = 1.0f; // seconds
    bool operator==(const Settings &) const = default;
  };
  struct Grid {
    std::array<uint32_t, 2> cells{};
    PhVector2f cell{0.0f, 0.0f};
    // Of a step: more where a ripple goes further in one than it can.
    uint32_t parts = 1;
    float speed = 0.0f; // as fast as that lets it be
    bool operator==(const Grid &) const = default;
  };
  static Grid gridOf(const Settings &settings);

  // Something that falls in, once.
  struct Drop {
    PhVector2f at{0.0f, 0.0f};
    float radius = 0.1f;
    float depth = 0.05f; // of the hollow; below 0 it is a swell
  };
  // Many small balls in it: a point cloud's points, particles. Whoever fills
  // it holds the buffer until prepare() is over.
  struct Points {
    PhGpuBuffer *buffer = nullptr;
    PhPointLayout layout = PhPointLayout::Packed;
    uint32_t count = 0;
    float radius = 0.05f;
    PhMatrix4f toWater = PhMatrix4f::Identity();
  };
  static constexpr uint32_t MostPoints = 262144; // of more, every other

  PhWaterRipples();
  ~PhWaterRipples();
  PhWaterRipples(const PhWaterRipples &) = delete;
  PhWaterRipples &operator=(const PhWaterRipples &) = delete;

  // Another grid begins again.
  void setSettings(const Settings &settings);
  const Settings &settings() const;
  const Grid &grid() const;
  // It is as it is that long after the start; earlier than it was, it begins
  // again. ⚠️ What was in it on the way there is not known: seek with care.
  void moveTo(double seconds);
  void setColliders(std::vector<PhParticleSystem::Collider> colliders);
  void setPoints(const Points &points);
  void add(const Drop &drop);
  void clear();

  // Steps that are still to be done.
  uint64_t behind() const;
  // Does up to so many of them and lets go of the rest. `waves`: what stands
  // where the wind's do meets them there; null for none. Outside any pass.
  // False when the GPU would not.
  bool prepare(PhGpuCommandBuffer &commands, uint32_t mostSteps,
               const PhWaterWaves *waves);
  // Nothing has moved in it for so long that it lies still: there is no
  // texture then, and no work.
  bool isCalm() const;

  // How high it stands, how steep it is along x and z, and the foam; null
  // while it is calm.
  PhGpuTexture *shown() const;

  // For what is born of it (PhWaterChurn), by the cell, along x first: a Cell
  // each, and how fast the water is thrown up, a float. Null while it is calm.
  PhGpuBuffer *cells() const;
  PhGpuBuffer *stirs() const;

  struct Cell {
    float height = 0.0f;
    float speed = 0.0f;
    float foam = 0.0f;
    float taken = 0.0f; // how deep something is in it
  };
  // For tests: along x first. Waits for the GPU.
  std::vector<Cell> read() const;
  void release();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
