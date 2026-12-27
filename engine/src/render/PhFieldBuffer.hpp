#pragma once

#include "render/PhDistanceField.hpp"
#include "render/PhHeightField.hpp"
#include "render/PhVolumeFlow.hpp"

#include <cstdint>
#include <memory>
#include <variant>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuDevice;

// What colliders and forces look up by place, in one buffer: the distances to
// meshes as distance_field.hlsli reads them and the heights of the ground as
// height_field.hlsli does, then the air of volumes as air_field.hlsli does.
class PhFieldBuffer {
public:
  using Field = std::variant<std::shared_ptr<const PhDistanceField>,
                             std::shared_ptr<const PhHeightField>>;

  PhFieldBuffer();
  ~PhFieldBuffer();

  // Those that at() is asked for next; the same fields again, and air of the
  // same size, cost nothing here. The textures are held until write().
  void hold(std::vector<Field> fields, const std::vector<PhVolumeFlow> &flows);
  // Where one of them begins, in steps of 16 bytes.
  float at(const PhDistanceField *field) const;
  float at(const PhHeightField *field) const;
  float at(const PhVolumeFlow &flow) const;

  // There is a buffer after it, whether or not it holds any.
  bool upload(PhGpuDevice &device);
  // The air as it is now, after upload(); outside any pass. False when the GPU
  // would not.
  bool write(PhGpuCommandBuffer &commands);
  PhGpuBuffer *buffer() const { return _buffer.get(); }
  void release();

private:
  struct Held {
    Field field;
    uint32_t at = 0;
  };
  struct Air {
    PhVolumeFlow flow;
    uint32_t at = 0;
  };
  std::vector<Held> _held;
  std::vector<Air> _air;
  float placeOf(const void *field) const;
  // In steps of 16 bytes: of the fields, and of all.
  uint32_t _fieldSize = 0;
  uint32_t _size = 0;
  bool _stale = true;
  std::unique_ptr<PhGpuBuffer> _buffer;
};
