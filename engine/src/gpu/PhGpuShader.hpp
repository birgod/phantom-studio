#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhGpuDevice;
struct SDL_GPUDevice;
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

  // Load shader bytecode from files. Shaders are authored in HLSL and compiled
  // to the platform's form: .spv paths resolve as .dxil on Windows and .msl on
  // Apple.
  bool loadVertexBytecodeFromFile(const std::string &path,
                                  const std::string &entryPoint = "main");
  bool loadFragmentBytecodeFromFile(const std::string &path,
                                    const std::string &entryPoint = "main");

  // Resource counts (must be set before create())
  void setVertexUniformBufferCount(uint32_t count);
  void setFragmentUniformBufferCount(uint32_t count);
  void setFragmentSamplerCount(uint32_t count);
  // Textures the vertex stage samples (t../s.. in space0, before its storage
  // buffers), bound with PhGpuCommandBuffer::bindVertexSampler.
  void setVertexSamplerCount(uint32_t count);
  // Read-only storage buffers the vertex stage reads (t.. in space0),
  // bound with PhGpuCommandBuffer::bindVertexStorageBuffers.
  void setVertexStorageBufferCount(uint32_t count);
  // Those the fragment stage reads (t.. in space2, after its samplers), bound
  // with PhGpuCommandBuffer::bindFragmentStorageBuffers.
  void setFragmentStorageBufferCount(uint32_t count);

  // Create shader using the current configuration
  bool create();

  void destroy();

  bool isValid() const;

  // Check if shader has a specific stage
  bool hasStage(PhGpuShaderStage stage) const;

private:
  bool loadVertexBytecode(const PhByteArray &bytecode,
                          const std::string &entryPoint);
  bool loadFragmentBytecode(const PhByteArray &bytecode,
                            const std::string &entryPoint);

  // Internal initialization (called by PhGpuDevice)
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                    void *vertexShader, void *fragmentShader);

  // Native shader access (for internal use)
  void *nativeVertexShader() const;
  void *nativeFragmentShader() const;

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
