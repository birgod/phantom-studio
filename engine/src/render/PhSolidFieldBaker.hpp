#pragma once

#include "math/PhVector.hpp"
#include "render/PhSolidSurface3d.hpp"

#include <array>
#include <cstdint>
#include <memory>

class PhGpuBuffer;
struct PhDistanceField;

// How far places are from a solid graph's shape, as a mesh's PhDistanceField
// has it: worked out on the GPU, and brought back without waiting for it. As
// fine as a mesh's; what is thinner than a cell of it is not there. One thread
// at a time asks.
class PhSolidFieldBaker {
public:
  PhSolidFieldBaker();
  ~PhSolidFieldBaker();
  PhSolidFieldBaker(const PhSolidFieldBaker &) = delete;
  PhSolidFieldBaker &operator=(const PhSolidFieldBaker &) = delete;

  // Of `surface` in the box it has, `scale` times as large along each axis, in
  // metres round the middle of that. The last one that is ready, which for a
  // shape that keeps changing is some frames behind it, and null before the
  // first. While a movie is rendered it is always this one. With `cells` that
  // many along the longest side, rather than as fine as a mesh's.
  std::shared_ptr<const PhDistanceField> of(const PhSolidSurface3d &surface,
                                            const PhVector3f &scale,
                                            double time, int cells = 0);
  // Whether one is on its way: update() takes it once it is there.
  bool isBusy() const { return _making != nullptr; }
  void update();

private:
  bool start(const PhSolidSurface3d &surface,
             const PhSolidSurface3d::Grid &grid, double time,
             uint64_t signature);
  void finish();

  std::shared_ptr<const PhDistanceField> _field;
  uint64_t _made = 0;
  std::shared_ptr<PhDistanceField> _making;
  uint64_t _makingOf = 0;
  std::unique_ptr<PhGpuBuffer> _buffer;
};
