#pragma once

#include "gpu/PhGpuBuffer.hpp"

#include <cstdint>
#include <memory>
#include <span>

class PhGpuDevice;
class PhGpuUploads;

// Room for the corners and indices of many small shapes in few buffers of the
// process. A buffer of its own for each takes the driver a third of a
// millisecond to make, and SDL looks through all that a frame uses for each
// that is bound.
namespace PhGeometryPool {

// Where one's are. Given back with it: move only.
class Place {
public:
  Place();
  ~Place();
  Place(Place &&) noexcept;
  Place &operator=(Place &&) noexcept;

  // False also once the device it was on is gone.
  bool isValid() const;
  PhGpuBuffer &buffer() const;
  uint32_t offset() const; // bytes, to a multiple of 16
  uint32_t size() const;

  struct Impl;

private:
  friend Place take(PhGpuDevice &device, PhGpuBufferType type, uint32_t bytes);
  std::unique_ptr<Impl> _impl;
};

// Of a vertex or an index buffer, with room for `bytes` and up to twice that.
// Not valid where there is none.
Place take(PhGpuDevice &device, PhGpuBufferType type, uint32_t bytes);

// With what else is sent, or by itself (PhGpuUploads). What is drawn with what
// was there has to be submitted before.
bool send(PhGpuDevice &device, const Place &place,
          std::span<const uint8_t> data, PhGpuUploads *with);

} // namespace PhGeometryPool