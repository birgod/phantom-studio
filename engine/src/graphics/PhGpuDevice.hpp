#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhGpuCommandBuffer;

class PH_API PhGpuDevice {
public:
  PhGpuDevice();
  ~PhGpuDevice();

  // Lifecycle
  bool initialize(bool enableValidation = false);
  void finalize();
  bool isInitialized() const;

  // Device info
  std::string getDeviceName() const;
  std::string getDriverName() const;

  // Resource creation
  std::unique_ptr<PhGpuTexture> createTexture(const PhGpuTextureDesc &desc);

  // Create texture that can export native handle (for Qt RHI interop)
  // Uses SDL_Texture internally to enable getNativeHandle()
  std::unique_ptr<PhGpuTexture>
  createTextureForExport(const PhGpuTextureDesc &desc);

  // External texture import (for Qt RHI interop)
  std::unique_ptr<PhGpuTexture>
  createTextureFromNative(uint64_t nativeHandle, PhGpuNativeTextureType type,
                          const PhGpuTextureDesc &desc);

  // Command buffer
  std::unique_ptr<PhGpuCommandBuffer> acquireCommandBuffer();
  bool submit(PhGpuCommandBuffer &commandBuffer);

  // Texture download (GPU -> CPU)
  bool downloadTexture(PhGpuCommandBuffer &commandBuffer,
                       const PhGpuTexture &texture, void *destination);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
