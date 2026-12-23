#pragma once

#include "math/PhAABB.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <utility>
#include <vector>

class PhGpuBuffer;
class PhPointCloud;

// A point as the shaders have it (points.hlsli).
struct PhGpuPoint {
  float position[3] = {0.0f, 0.0f, 0.0f};
  // Times what whoever draws it makes of one; 0 is a point that is not shown,
  // which everything passes over. A filter leaves those where they are, so how
  // many there are need never be asked of the GPU.
  float size = 1.0f;
  float rotation[4] = {0.0f, 0.0f, 0.0f, 1.0f}; // x, y, z, w
  float color[4] = {1.0f, 1.0f, 1.0f, 1.0f};    // as authored, for a display
  float velocity[3] = {0.0f, 0.0f, 0.0f};       // a second
  float intensity = 0.0f;                       // PhPointCloud's
  float custom[4] = {0.0f, 0.0f, 0.0f, 0.0f};   // whatever they are used for

  bool isShown() const { return size > 0.0f; }
};
static_assert(sizeof(PhGpuPoint) == 80);

// How points lie in a buffer.
enum class PhPointLayout : uint8_t {
  Packed, // PhPointCloud::PackedPoint
  Full,   // PhGpuPoint
};

// Points that stay on the GPU: what a "points" pin of a graph carries from one
// node to the next (PhPointOps), without the CPU ever seeing one. Never changed
// once made, as whoever holds it may be drawing it.
class PH_API PhGpuPoints {
public:
  static constexpr uint32_t Stride = sizeof(PhGpuPoint);
  // As many as one dispatch can go through.
  static constexpr uint32_t MostPoints = 4'000'000;

  PhGpuPoints(std::shared_ptr<PhGpuBuffer> buffer, uint32_t count,
              const PhAABB &bounds, float largest = 1.0f)
      : _buffer(std::move(buffer)), _count(count), _bounds(bounds),
        _largest(largest) {}

  // The first MostPoints of a cloud. Null without a GPU.
  static std::shared_ptr<PhGpuPoints> fromCloud(const PhPointCloud &cloud);
  // Room for so many, to be written by a compute shader and then made points
  // of: a buffer nobody holds any more where there is one. Null without a GPU.
  static std::shared_ptr<PhGpuBuffer> newBuffer(uint32_t count);

  const std::shared_ptr<PhGpuBuffer> &buffer() const { return _buffer; }
  // Those not shown too.
  uint32_t count() const { return _count; }
  // What they are all within, as far as can be told without asking the GPU:
  // often more than they take up.
  const PhAABB &bounds() const { return _bounds; }
  // No point is sized more than this, told in the same way.
  float largest() const { return _largest; }

  // ⚠️ Waits for the GPU: for scripts, tests and diagnosis, not for a frame.
  std::vector<PhGpuPoint> read() const;

private:
  std::shared_ptr<PhGpuBuffer> _buffer;
  uint32_t _count = 0;
  PhAABB _bounds;
  float _largest = 1.0f;
};
