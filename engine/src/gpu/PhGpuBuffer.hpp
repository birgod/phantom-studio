#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhGpuDevice;
struct SDL_GPUDevice;
class PhByteArray;
class PhGpuCommandBuffer;

// Buffer type
enum class PhGpuBufferType : uint8_t {
  Vertex,
  Index,
  Uniform,
  Storage,
  // How much a draw or a dispatch does, written by a compute shader
  // (PhGpuCommandBuffer::drawIndexedIndirect, dispatchIndirect).
  Arguments,
};

// Buffer usage flags
enum class PhGpuBufferUsage : uint8_t {
  Static,  // Data will be set once and used many times
  Dynamic, // Data will be updated frequently
  Stream   // Data will be updated every frame
};

// Buffer descriptor
struct PhGpuBufferDesc {
  PhGpuBufferType type = PhGpuBufferType::Vertex;
  PhGpuBufferUsage usage = PhGpuBufferUsage::Static;
  uint32_t size = 0;
  // A vertex or index buffer a compute shader writes (skinning on the GPU).
  bool computeWritable = false;
  // A vertex buffer a compute shader reads (particles sent out from a mesh).
  bool computeReadable = false;
};

class PH_API PhGpuBuffer {
  friend class PhGpuDevice;
  friend class PhGpuCommandBuffer;

public:
  PhGpuBuffer();
  ~PhGpuBuffer();

  PhGpuBuffer(PhGpuBuffer &&) noexcept;
  PhGpuBuffer &operator=(PhGpuBuffer &&) noexcept;

  // Configuration (call before create())
  void setType(PhGpuBufferType type);
  void setUsage(PhGpuBufferUsage usage);
  void setSize(uint32_t size);
  void setComputeWritable(bool writable);
  void setComputeReadable(bool readable);

  // Create buffer using the current configuration
  bool create();

  void destroy();

  bool isValid() const;

  PhGpuBufferType type() const;
  PhGpuBufferUsage usage() const;
  uint32_t size() const;

  // Update buffer data
  bool update(const PhByteArray &data, uint32_t offset = 0);

  // What the GPU holds, once everything submitted so far has run. ⚠️ Waits for
  // it: for tests and diagnosis, not for a frame.
  bool read(std::vector<uint8_t> &out) const;
  // The first `bytes` of the same, without waiting: asked for now, and taken
  // once the GPU has got that far. One at a time: false while one is on its
  // way. takeRead() is true once, and gives nothing where the device is gone.
  bool startRead(uint32_t bytes);
  bool takeRead(std::vector<uint8_t> &out);

  // Native buffer access (for debugging/interop)
  void *nativeBuffer() const;

private:
  // Internal initialization (called by PhGpuDevice)
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device, void *buffer,
                    const PhGpuBufferDesc &desc);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
