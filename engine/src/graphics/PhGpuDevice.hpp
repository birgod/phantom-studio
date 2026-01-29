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
  std::unique_ptr<PhGpuBuffer> createBuffer(const PhGpuBufferDesc &desc);

  // Create buffer with initial data (using PhByteArray)
  std::unique_ptr<PhGpuBuffer> createBuffer(const PhGpuBufferDesc &desc,
                                            const PhByteArray &initialData);

  // Resource creation - Shaders
  // Create shader from SPIR-V bytecode (using PhByteArray)
  std::unique_ptr<PhGpuShader>
  createShaderFromSpirv(const PhByteArray &vertexSpirv,
                        const PhByteArray &fragmentSpirv,
                        const char *vertexEntryPoint = "main",
                        const char *fragmentEntryPoint = "main");

  // Create shader from SPIR-V files
  std::unique_ptr<PhGpuShader>
  createShaderFromSpirvFiles(const std::string &vertexPath,
                             const std::string &fragmentPath,
                             const char *vertexEntryPoint = "main",
                             const char *fragmentEntryPoint = "main");

  // Resource creation - Pipelines
  std::unique_ptr<PhGpuPipeline>
  createGraphicsPipeline(const PhGpuGraphicsPipelineDesc &desc);

  // Command buffer
  std::unique_ptr<PhGpuCommandBuffer> acquireCommandBuffer();

  // Get native device handle (for debugging)
  void *nativeDevice() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
