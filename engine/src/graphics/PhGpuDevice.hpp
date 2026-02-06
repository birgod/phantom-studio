#pragma once

#include "PhApi.hpp"
#include "PhGpuTexture.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhGpuCommandBuffer;
class PhGpuBuffer;
struct PhGpuBufferDesc;
class PhGpuShader;
class PhGpuPipeline;
struct PhGpuGraphicsPipelineDesc;
class PhByteArray;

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

  // Resource creation - Textures
  // Create an uninitialized texture object (call create() on it later)
  std::unique_ptr<PhGpuTexture> newTexture();

  // Resource creation - Buffers
  std::unique_ptr<PhGpuBuffer> newBuffer();

  // Resource creation - Shaders
  // Create an uninitialized shader object (call create() on it later)
  std::unique_ptr<PhGpuShader> newShader();

  // Resource creation - Pipelines
  // Create an uninitialized pipeline object (call create() on it later)
  std::unique_ptr<PhGpuPipeline> newPipeline();

  // Command buffer
  std::unique_ptr<PhGpuCommandBuffer> acquireCommandBuffer();

  // Get native device handle (for debugging)
  void *nativeDevice() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
