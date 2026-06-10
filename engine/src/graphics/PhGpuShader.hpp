#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>
#include <string>

class PhGpuDevice;
class PhByteArray;

// Shader stage
enum class PhGpuShaderStage : uint8_t { Vertex, Fragment, Compute };

class PH_API PhGpuShader {
  friend class PhGpuDevice;
  friend class PhGpuPipeline;

public:
  PhGpuShader();
  ~PhGpuShader();

  PhGpuShader(PhGpuShader &&) noexcept;
  PhGpuShader &operator=(PhGpuShader &&) noexcept;

  // Load backend-native shader bytecode. Source-style SPIR-V names are mapped
  // to the platform shader artifact in the file-loading helpers below.
  bool loadVertexSpirv(const PhByteArray &spirv,
                       const std::string &entryPoint = "main");
  bool loadFragmentSpirv(const PhByteArray &spirv,
                         const std::string &entryPoint = "main");

  // Load shader bytecode from files. On Windows, .spv paths resolve as .dxil;
  // on Apple, .spv paths resolve as .msl.
  bool loadVertexSpirvFromFile(const std::string &path,
                               const std::string &entryPoint = "main");
  bool loadFragmentSpirvFromFile(const std::string &path,
                                 const std::string &entryPoint = "main");

  // Resource counts (must be set before create())
  void setVertexUniformBufferCount(uint32_t count);
  void setFragmentUniformBufferCount(uint32_t count);
  void setFragmentSamplerCount(uint32_t count);

  // Create shader using the current configuration
  bool create();

  void destroy();

  bool isValid() const;

  // Check if shader has a specific stage
  bool hasStage(PhGpuShaderStage stage) const;

private:
  // Internal initialization (called by PhGpuDevice)
  void initInternal(void *device, void *vertexShader, void *fragmentShader);

  // Native shader access (for internal use)
  void *nativeVertexShader() const;
  void *nativeFragmentShader() const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
