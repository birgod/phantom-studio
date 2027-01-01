#pragma once

#include "core/PhByteArray.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>

class PhGpuBuffer;
class PhGpuComputePipeline;
class PhGpuDevice;
class PhGpuSampler;
class PhGpuTexture;
enum class PhGpuBufferType : uint8_t;

// What the parts of a water surface share on the GPU: their shaders and
// samplers, one for the whole process.
class PhWaterStages {
public:
  enum Stage : size_t {
    WavesGo,
    WavesSum,
    WavesShow,
    RipplesClear,
    RipplesPoints,
    RipplesPress,
    RipplesBlur,
    RipplesStep,
    RipplesShow,
    Mesh,
    Churn,
    Float,
    Count
  };
  // Threads of a group: along each side of a square, and along a line.
  static constexpr uint32_t Square = 8;
  static constexpr uint32_t Line = 64;

  // Null without a GPU, or when it would not. Under the GPU lock.
  static const PhWaterStages *get();
  static PhGpuDevice *device();

  PhGpuComputePipeline &operator[](Stage stage) const { return *_made[stage]; }
  // Between the texels and the levels: over and over, or up to the edge.
  PhGpuSampler &repeating() const { return *_repeating; }
  PhGpuSampler &ending() const { return *_ending; }
  // Stands for one that is not there: it has to be bound all the same.
  PhGpuTexture &none() const { return *_none; }

  // ── Making what they work on ──────────────────────────────────────────────
  static std::unique_ptr<PhGpuBuffer>
  newBuffer(PhGpuDevice &device, size_t bytes, PhGpuBufferType type);
  // Of four halves, with all its levels, written by a shader.
  static std::unique_ptr<PhGpuTexture>
  newTexture(PhGpuDevice &device, uint32_t width, uint32_t height);
  template <typename T> static PhByteArray bytesOf(const T &value) {
    return PhByteArray(reinterpret_cast<const uint8_t *>(&value),
                       sizeof(value));
  }
  static uint32_t groups(uint32_t count, uint32_t each) {
    return (count + each - 1) / each;
  }

  PhWaterStages();
  ~PhWaterStages();

private:
  bool make(PhGpuDevice &device);

  std::array<std::unique_ptr<PhGpuComputePipeline>, Count> _made;
  std::unique_ptr<PhGpuSampler> _repeating, _ending;
  std::unique_ptr<PhGpuTexture> _none;
};
