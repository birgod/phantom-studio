#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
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

  // Command buffer
  std::unique_ptr<PhGpuCommandBuffer> acquireCommandBuffer();
  bool submit(PhGpuCommandBuffer &commandBuffer);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
