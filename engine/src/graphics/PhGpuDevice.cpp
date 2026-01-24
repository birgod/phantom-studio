#include "PhGpuDevice.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_render.h>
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
  SDL_Renderer *renderer = nullptr; // For texture interop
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

  // Create a GPU-based renderer using the same device for texture interop
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetPointerProperty(props, SDL_PROP_RENDERER_CREATE_GPU_DEVICE_POINTER,
                         _impl->device);
  _impl->renderer = SDL_CreateRendererWithProperties(props);
  SDL_DestroyProperties(props);

  if (!_impl->renderer) {
    std::cerr << "Warning: Failed to create renderer for texture interop: "
              << SDL_GetError() << std::endl;
    // Continue without renderer - native texture import won't work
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

  if (_impl->renderer) {
    SDL_DestroyRenderer(_impl->renderer);
    _impl->renderer = nullptr;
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

std::unique_ptr<PhGpuTexture>
PhGpuDevice::createTextureForExport(const PhGpuTextureDesc &desc) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  if (!_impl->renderer) {
    std::cerr << "Error: Renderer not available for exportable textures."
              << std::endl;
    return nullptr;
  }

  // Convert format to SDL_PixelFormat
  SDL_PixelFormat pixelFormat = SDL_PIXELFORMAT_RGBA8888;
  switch (desc.format) {
  case PhGpuTextureFormat::RGBA8:
    pixelFormat = SDL_PIXELFORMAT_RGBA8888;
    break;
  case PhGpuTextureFormat::BGRA8:
    pixelFormat = SDL_PIXELFORMAT_BGRA8888;
    break;
  default:
    std::cerr << "Warning: Unsupported format for export, using RGBA8."
              << std::endl;
    break;
  }

  // Determine texture access based on usage
  SDL_TextureAccess access = SDL_TEXTUREACCESS_TARGET;

  // Create SDL_Texture which internally creates SDL_GPUTexture
  SDL_Texture *sdlTexture = SDL_CreateTexture(
      _impl->renderer, pixelFormat, access, desc.width, desc.height);

  if (!sdlTexture) {
    std::cerr << "Error: Failed to create exportable texture: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  // Get the SDL_GPUTexture from the SDL_Texture
  SDL_PropertiesID texProps = SDL_GetTextureProperties(sdlTexture);
  auto *gpuTexture = static_cast<SDL_GPUTexture *>(
      SDL_GetPointerProperty(texProps, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER,
                             nullptr));

  if (!gpuTexture) {
    std::cerr << "Error: Failed to get GPU texture from SDL_Texture: "
              << SDL_GetError() << std::endl;
    SDL_DestroyTexture(sdlTexture);
    return nullptr;
  }

  auto texture = std::make_unique<PhGpuTexture>();
  texture->initFromSdlTexture(_impl->device, sdlTexture, gpuTexture, desc);

  return texture;
}

std::unique_ptr<PhGpuTexture>
PhGpuDevice::createTextureFromNative(uint64_t nativeHandle,
                                     PhGpuNativeTextureType type,
                                     const PhGpuTextureDesc &desc) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  if (!_impl->renderer) {
    std::cerr << "Error: Renderer not available for texture interop."
              << std::endl;
    return nullptr;
  }

  // Create properties for the texture
  SDL_PropertiesID props = SDL_CreateProperties();

  // Set the native texture handle based on type
  switch (type) {
  case PhGpuNativeTextureType::Vulkan:
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_VULKAN_TEXTURE_NUMBER,
                          static_cast<Sint64>(nativeHandle));
    break;
  case PhGpuNativeTextureType::D3D12:
    SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_D3D12_TEXTURE_POINTER,
                           reinterpret_cast<void *>(nativeHandle));
    break;
  case PhGpuNativeTextureType::Metal:
    // Note: SDL3 only supports CVPixelBufferRef for Metal texture interop,
    // not direct MTLTexture. This may not work for Qt RHI MTLTexture sharing.
    SDL_SetPointerProperty(props,
                           SDL_PROP_TEXTURE_CREATE_METAL_PIXELBUFFER_POINTER,
                           reinterpret_cast<void *>(nativeHandle));
    break;
  }

  // Set texture dimensions and format
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER, desc.width);
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,
                        desc.height);

  // Create SDL_Texture wrapping the native texture
  SDL_Texture *sdlTexture =
      SDL_CreateTextureWithProperties(_impl->renderer, props);
  SDL_DestroyProperties(props);

  if (!sdlTexture) {
    std::cerr << "Error: Failed to create texture from native handle: "
              << SDL_GetError() << std::endl;
    return nullptr;
  }

  // Get the SDL_GPUTexture from the SDL_Texture
  SDL_PropertiesID texProps = SDL_GetTextureProperties(sdlTexture);
  auto *gpuTexture = static_cast<SDL_GPUTexture *>(
      SDL_GetPointerProperty(texProps, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER,
                             nullptr));

  if (!gpuTexture) {
    std::cerr << "Error: Failed to get GPU texture from SDL_Texture: "
              << SDL_GetError() << std::endl;
    SDL_DestroyTexture(sdlTexture);
    return nullptr;
  }

  auto texture = std::make_unique<PhGpuTexture>();
  texture->initFromSdlTexture(_impl->device, sdlTexture, gpuTexture, desc);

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
