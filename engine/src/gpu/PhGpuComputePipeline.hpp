#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>

struct SDL_GPUDevice;

// A compute shader made ready to dispatch (PhGpuCommandBuffer's compute pass).
// Authored in HLSL as `<name>.comp.hlsl` and compiled to the platform's form
// like the other shaders; its resources follow SDL_GPU's spaces: sampled
// textures t[n] with their samplers s[n], and after them the read-only storage
// buffers, in space0, textures it writes u[n] and after them the read-write
// buffers in space1, uniform buffers b[n] in space2. The counts and the thread
// group size given here are the shader's: they are not read from it.
//
// ⚠️ A texture it writes says its format, which Vulkan goes by:
// `[[vk::image_format("rgba16f")]] RWTexture3D<float4>`.
class PH_API PhGpuComputePipeline {
  friend class PhGpuDevice;

public:
  struct Desc {
    std::string path; // "exe://shader/<name>.comp.spv"
    std::string entryPoint = "main";
    uint32_t samplers = 0;
    uint32_t readOnlyStorageBuffers = 0;
    uint32_t readWriteStorageTextures = 0;
    uint32_t readWriteStorageBuffers = 0;
    uint32_t uniformBuffers = 0;
    uint32_t threadsX = 64, threadsY = 1, threadsZ = 1;
  };

  PhGpuComputePipeline();
  ~PhGpuComputePipeline();
  PhGpuComputePipeline(const PhGpuComputePipeline &) = delete;
  PhGpuComputePipeline &operator=(const PhGpuComputePipeline &) = delete;

  bool create(const Desc &desc);
  void destroy();
  bool isValid() const;

  const Desc &desc() const;
  void *nativePipeline() const;

private:
  void initInternal(const std::weak_ptr<SDL_GPUDevice> &device);

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
