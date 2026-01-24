#include "PhGpuDevice.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <iostream>

namespace {

SDL_GPUTextureType convertTextureType(PhGpuTextureType type) {
  switch (type) {
  case PhGpuTextureType::Texture2D:
    return SDL_GPU_TEXTURETYPE_2D;
  case PhGpuTextureType::Texture2DArray:
    return SDL_GPU_TEXTURETYPE_2D_ARRAY;
  case PhGpuTextureType::Texture3D:
    return SDL_GPU_TEXTURETYPE_3D;
  case PhGpuTextureType::Cube:
    return SDL_GPU_TEXTURETYPE_CUBE;
  case PhGpuTextureType::CubeArray:
    return SDL_GPU_TEXTURETYPE_CUBE_ARRAY;
  default:
    return SDL_GPU_TEXTURETYPE_2D;
  }
}

SDL_GPUTextureFormat convertTextureFormat(PhGpuTextureFormat format) {
  switch (format) {
  case PhGpuTextureFormat::R8:
    return SDL_GPU_TEXTUREFORMAT_R8_UNORM;
  case PhGpuTextureFormat::RG8:
    return SDL_GPU_TEXTUREFORMAT_R8G8_UNORM;
  case PhGpuTextureFormat::RGBA8:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  case PhGpuTextureFormat::BGRA8:
    return SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
  case PhGpuTextureFormat::R16:
    return SDL_GPU_TEXTUREFORMAT_R16_UNORM;
  case PhGpuTextureFormat::RG16:
    return SDL_GPU_TEXTUREFORMAT_R16G16_UNORM;
  case PhGpuTextureFormat::RGBA16:
    return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
  case PhGpuTextureFormat::R16F:
    return SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
  case PhGpuTextureFormat::RG16F:
    return SDL_GPU_TEXTUREFORMAT_R16G16_FLOAT;
  case PhGpuTextureFormat::RGBA16F:
    return SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
  case PhGpuTextureFormat::R32F:
    return SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
  case PhGpuTextureFormat::RG32F:
    return SDL_GPU_TEXTUREFORMAT_R32G32_FLOAT;
  case PhGpuTextureFormat::RGBA32F:
    return SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
  case PhGpuTextureFormat::D16:
    return SDL_GPU_TEXTUREFORMAT_D16_UNORM;
  case PhGpuTextureFormat::D24S8:
    return SDL_GPU_TEXTUREFORMAT_D24_UNORM_S8_UINT;
  case PhGpuTextureFormat::D32F:
    return SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
  case PhGpuTextureFormat::D32FS8:
    return SDL_GPU_TEXTUREFORMAT_D32_FLOAT_S8_UINT;
  default:
    return SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  }
}

SDL_GPUTextureUsageFlags convertTextureUsage(PhGpuTextureUsage usage) {
  SDL_GPUTextureUsageFlags flags = 0;
  if (hasFlag(usage, PhGpuTextureUsage::Sampler)) {
    flags |= SDL_GPU_TEXTUREUSAGE_SAMPLER;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ColorTarget)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
  }
  if (hasFlag(usage, PhGpuTextureUsage::DepthStencilTarget)) {
    flags |= SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET;
  }
  if (hasFlag(usage, PhGpuTextureUsage::GraphicsStorage)) {
    flags |= SDL_GPU_TEXTUREUSAGE_GRAPHICS_STORAGE_READ;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ComputeStorageRead)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_READ;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ComputeStorageWrite)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_WRITE;
  }
  if (hasFlag(usage, PhGpuTextureUsage::ComputeStorageSimultaneousReadWrite)) {
    flags |= SDL_GPU_TEXTUREUSAGE_COMPUTE_STORAGE_SIMULTANEOUS_READ_WRITE;
  }
  return flags;
}

} // namespace

struct PhGpuDevice::Impl {
  SDL_GPUDevice *device = nullptr;
  bool initialized = false;
};

PhGpuDevice::PhGpuDevice() : _impl(std::make_unique<Impl>()) {}

PhGpuDevice::~PhGpuDevice() { finalize(); }

bool PhGpuDevice::initialize(bool enableValidation) {
  if (_impl->initialized) {
    std::cerr << "Error: PhGpuDevice already initialized." << std::endl;
    return false;
  }

  _impl->device =
      SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, enableValidation, nullptr);

  if (!_impl->device) {
    std::cerr << "Error: Failed to create GPU device: " << SDL_GetError()
              << std::endl;
    return false;
  }

  _impl->initialized = true;

  std::cout << "PhGpuDevice Initialized: " << getDeviceName() << " ("
            << getDriverName() << ")" << std::endl;

  return true;
}

void PhGpuDevice::finalize() {
  if (!_impl->initialized) {
    return;
  }

  if (_impl->device) {
    SDL_DestroyGPUDevice(_impl->device);
    _impl->device = nullptr;
  }

  _impl->initialized = false;

  std::cout << "PhGpuDevice Finalized." << std::endl;
}

bool PhGpuDevice::isInitialized() const { return _impl->initialized; }

std::string PhGpuDevice::getDeviceName() const {
  if (!_impl->device) {
    return "";
  }
  const char *name = SDL_GetGPUDeviceDriver(_impl->device);
  return name ? name : "";
}

std::string PhGpuDevice::getDriverName() const {
  if (!_impl->device) {
    return "";
  }
  const char *driver = SDL_GetGPUDeviceDriver(_impl->device);
  return driver ? driver : "";
}

std::unique_ptr<PhGpuTexture>
PhGpuDevice::createTexture(const PhGpuTextureDesc &desc) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  SDL_GPUTextureCreateInfo createInfo{};
  createInfo.type = convertTextureType(desc.type);
  createInfo.format = convertTextureFormat(desc.format);
  createInfo.usage = convertTextureUsage(desc.usage);
  createInfo.width = desc.width;
  createInfo.height = desc.height;
  createInfo.layer_count_or_depth = desc.depthOrLayers;
  createInfo.num_levels = desc.mipLevels;
  createInfo.sample_count =
      static_cast<SDL_GPUSampleCount>(desc.sampleCount);

  SDL_GPUTexture *sdlTexture = SDL_CreateGPUTexture(_impl->device, &createInfo);
  if (!sdlTexture) {
    std::cerr << "Error: Failed to create texture: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  auto texture = std::make_unique<PhGpuTexture>();
  texture->initInternal(_impl->device, sdlTexture, desc);

  return texture;
}

std::unique_ptr<PhGpuCommandBuffer> PhGpuDevice::acquireCommandBuffer() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  SDL_GPUCommandBuffer *sdlCmdBuffer =
      SDL_AcquireGPUCommandBuffer(_impl->device);
  if (!sdlCmdBuffer) {
    std::cerr << "Error: Failed to acquire command buffer: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  auto cmdBuffer = std::make_unique<PhGpuCommandBuffer>();
  cmdBuffer->initInternal(_impl->device, sdlCmdBuffer);

  return cmdBuffer;
}

bool PhGpuDevice::submit(PhGpuCommandBuffer &commandBuffer) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return false;
  }

  if (!commandBuffer.isValid()) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return false;
  }

  // Get the native command buffer before invalidating
  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  bool result = SDL_SubmitGPUCommandBuffer(sdlCmdBuffer);
  if (!result) {
    std::cerr << "Error: Failed to submit command buffer: " << SDL_GetError()
              << std::endl;
  }

  // Invalidate the command buffer after submission
  commandBuffer.invalidate();

  return result;
}

PH_REGISTRATION {
  PhType<PhGpuDevice>("PhGpuDevice")
      .constructor<>()
      .method("initialize", &PhGpuDevice::initialize)
      .method("finalize", &PhGpuDevice::finalize)
      .method("isInitialized", &PhGpuDevice::isInitialized)
      .method("getDeviceName", &PhGpuDevice::getDeviceName)
      .method("getDriverName", &PhGpuDevice::getDriverName);
}
