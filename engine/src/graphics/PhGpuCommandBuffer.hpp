#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include <cstdint>
#include <memory>

class PhGpuDevice;
class PhGpuTexture;

// Color target info for render pass
struct PhGpuColorTargetInfo {
  PhGpuTexture *texture = nullptr;
  PhColor clearColor;
  bool clear = true;
  bool store = true;
};

// Depth stencil target info for render pass
struct PhGpuDepthStencilTargetInfo {
  PhGpuTexture *texture = nullptr;
  float clearDepth = 1.0f;
  uint8_t clearStencil = 0;
  bool clearDepthEnabled = true;
  bool clearStencilEnabled = false;
  bool storeDepth = true;
  bool storeStencil = false;
};

class PH_API PhGpuCommandBuffer {
  friend class PhGpuDevice;

public:
  PhGpuCommandBuffer();
  ~PhGpuCommandBuffer();

  PhGpuCommandBuffer(const PhGpuCommandBuffer &) = delete;
  PhGpuCommandBuffer &operator=(const PhGpuCommandBuffer &) = delete;
  PhGpuCommandBuffer(PhGpuCommandBuffer &&) noexcept;
  PhGpuCommandBuffer &operator=(PhGpuCommandBuffer &&) noexcept;

  bool isValid() const;

  // Render pass
  bool beginRenderPass(const PhGpuColorTargetInfo *colorTargets,
                       uint32_t colorTargetCount,
                       const PhGpuDepthStencilTargetInfo *depthStencilTarget = nullptr);
  void endRenderPass();

  // TODO: Draw commands, compute pass, etc.

private:
  void initInternal(void *device, void *commandBuffer);
  void invalidate();
  void *nativeCommandBuffer() const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
