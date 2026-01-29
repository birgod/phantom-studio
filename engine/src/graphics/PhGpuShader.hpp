#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <memory>

class PhGpuDevice;
class PhByteArray;

// Shader stage
enum class PhGpuShaderStage : uint8_t {
  Vertex,
  Fragment,
  Compute
};

class PH_API PhGpuShader {
  friend class PhGpuDevice;
  friend class PhGpuPipeline;

public:
  PhGpuShader();
  ~PhGpuShader();

  PhGpuShader(PhGpuShader &&) noexcept;
  PhGpuShader &operator=(PhGpuShader &&) noexcept;

  // Configuration (call before create())
  void setVertexSpirv(const PhByteArray &spirv, const char *entryPoint = "main");
  void setFragmentSpirv(const PhByteArray &spirv, const char *entryPoint = "main");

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
