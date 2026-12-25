#include "gpu/PhGpuComputePipeline.hpp"

#include "core/PhLog.hpp"
#include "os/PhFile.hpp"

#include <string_view>
#include <vector>

#include <SDL3/SDL_gpu.h>

struct PhGpuComputePipeline::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUComputePipeline *pipeline = nullptr;
  Desc desc;
};

PhGpuComputePipeline::PhGpuComputePipeline()
    : _impl(std::make_unique<Impl>()) {}

PhGpuComputePipeline::~PhGpuComputePipeline() { destroy(); }

void PhGpuComputePipeline::initInternal(
    const std::weak_ptr<SDL_GPUDevice> &device) {
  _impl->device = device;
}

bool PhGpuComputePipeline::create(const Desc &desc) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  SDL_GPUDevice *device = gpu.get();
  if (!device || _impl->pipeline)
    return false;
  _impl->desc = desc;

  // The platform's form of the shader, as the other shaders are found.
  std::string path = desc.path;
  std::string entry = desc.entryPoint;
#if defined(__APPLE__)
  constexpr SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_MSL;
  if (path.ends_with(".spv"))
    path = path.substr(0, path.size() - 4) + ".msl";
  if (entry == "main")
    entry = "main0";
#elif defined(_WIN32)
  constexpr SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_DXIL;
  if (path.ends_with(".spv"))
    path = path.substr(0, path.size() - 4) + ".dxil";
#else
  constexpr SDL_GPUShaderFormat format = SDL_GPU_SHADERFORMAT_SPIRV;
#endif
  PhFile file(path);
  if (!file.open(PhFile::ReadOnly)) {
    PH_LOG_ERROR("Failed to open compute shader '{}'", path);
    return false;
  }
  const std::vector<uint8_t> code = file.readAllBytes();

  SDL_GPUComputePipelineCreateInfo info{};
  info.code = code.data();
  info.code_size = code.size();
  info.entrypoint = entry.c_str();
  info.format = format;
  info.num_samplers = desc.samplers;
  info.num_readonly_storage_buffers = desc.readOnlyStorageBuffers;
  info.num_readwrite_storage_textures = desc.readWriteStorageTextures;
  info.num_readwrite_storage_buffers = desc.readWriteStorageBuffers;
  info.num_uniform_buffers = desc.uniformBuffers;
  info.threadcount_x = desc.threadsX;
  info.threadcount_y = desc.threadsY;
  info.threadcount_z = desc.threadsZ;
  _impl->pipeline = SDL_CreateGPUComputePipeline(device, &info);
  if (!_impl->pipeline) {
    PH_LOG_ERROR("Failed to create compute pipeline '{}': {}", path,
                 SDL_GetError());
    return false;
  }
  return true;
}

void PhGpuComputePipeline::destroy() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (SDL_GPUDevice *device = gpu.get(); device && _impl->pipeline)
    SDL_ReleaseGPUComputePipeline(device, _impl->pipeline);
  _impl->pipeline = nullptr;
}

bool PhGpuComputePipeline::isValid() const {
  return _impl->pipeline != nullptr && !_impl->device.expired();
}

const PhGpuComputePipeline::Desc &PhGpuComputePipeline::desc() const {
  return _impl->desc;
}

void *PhGpuComputePipeline::nativePipeline() const { return _impl->pipeline; }
