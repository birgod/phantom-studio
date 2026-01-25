#include "PhGpuDevice.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_render.h>
#include <SDL3/SDL_version.h>
#include <SDL3/SDL_video.h>
#include <cstring>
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
  SDL_Renderer *renderer = nullptr; // For texture interop (GPU renderer)
  bool initialized = false;
};

PhGpuDevice::PhGpuDevice() : _impl(std::make_unique<Impl>()) {}

PhGpuDevice::~PhGpuDevice() { finalize(); }

bool PhGpuDevice::initialize(bool enableValidation) {
  if (_impl->initialized) {
    std::cerr << "Error: PhGpuDevice already initialized." << std::endl;
    return false;
  }

  // Print SDL3 version information
  int version = SDL_GetVersion();
  int major = SDL_VERSIONNUM_MAJOR(version);
  int minor = SDL_VERSIONNUM_MINOR(version);
  int patch = SDL_VERSIONNUM_MICRO(version);
  std::cout << "SDL3 Version: " << major << "." << minor << "." << patch
            << std::endl;
  std::cout << "SDL3 Revision: " << SDL_GetRevision() << std::endl;

  _impl->device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV,
                                      enableValidation, nullptr);

  if (!_impl->device) {
    std::cerr << "Error: Failed to create GPU device: " << SDL_GetError()
              << std::endl;
    return false;
  }

  // Create GPU renderer using SDL_CreateGPURenderer
  // Pass NULL for window to enable offscreen rendering
  std::cout << "Creating GPU renderer with SDL_CreateGPURenderer..."
            << std::endl;
  _impl->renderer = SDL_CreateGPURenderer(_impl->device, nullptr);

  if (!_impl->renderer) {
    std::cerr << "Warning: Failed to create renderer for texture interop: "
              << SDL_GetError() << std::endl;
    // Continue without renderer - native texture import won't work
  } else {
    std::cout << "Renderer created successfully: " << _impl->renderer
              << std::endl;

    // Check renderer info
    const char *rendererName = SDL_GetRendererName(_impl->renderer);
    std::cout << "Renderer name: " << (rendererName ? rendererName : "unknown")
              << std::endl;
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
  createInfo.sample_count = static_cast<SDL_GPUSampleCount>(desc.sampleCount);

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
  std::cout << "createTextureForExport: " << desc.width << "x" << desc.height
            << std::endl;

  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  if (!_impl->renderer) {
    std::cerr << "Error: Renderer not available for exportable textures."
              << std::endl;
    return nullptr;
  }

  std::cout << "Device and renderer available" << std::endl;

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

  // Step 1: Create SDL_GPUTexture directly
  SDL_GPUTextureCreateInfo createInfo{};
  createInfo.type = convertTextureType(desc.type);
  createInfo.format = convertTextureFormat(desc.format);
  createInfo.usage = convertTextureUsage(desc.usage);
  createInfo.width = desc.width;
  createInfo.height = desc.height;
  createInfo.layer_count_or_depth = desc.depthOrLayers;
  createInfo.num_levels = desc.mipLevels;
  createInfo.sample_count = static_cast<SDL_GPUSampleCount>(desc.sampleCount);

  std::cout << "Creating SDL_GPUTexture directly" << std::endl;
  SDL_GPUTexture *gpuTexture = SDL_CreateGPUTexture(_impl->device, &createInfo);

  if (!gpuTexture) {
    std::cerr << "Error: Failed to create GPU texture: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }
  std::cout << "SDL_GPUTexture created: " << gpuTexture << std::endl;

  // NOTE: SDL_GPU doesn't expose VkImage through public API
  // The GPU abstraction layer intentionally hides backend-specific handles

  // Step 2: Wrap the GPU texture in SDL_Texture using properties
  SDL_PropertiesID props = SDL_CreateProperties();
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,
                        desc.width);
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,
                        desc.height);
  SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_GPU_TEXTURE_POINTER,
                         gpuTexture);

  std::cout << "Wrapping GPU texture in SDL_Texture" << std::endl;
  SDL_Texture *sdlTexture =
      SDL_CreateTextureWithProperties(_impl->renderer, props);
  SDL_DestroyProperties(props);

  if (!sdlTexture) {
    std::cerr << "Error: Failed to wrap GPU texture in SDL_Texture: "
              << SDL_GetError() << std::endl;
    SDL_ReleaseGPUTexture(_impl->device, gpuTexture);
    return nullptr;
  }
  std::cout << "SDL_Texture wrapper created: " << sdlTexture << std::endl;

  // Verify that the SDL_Texture has the Vulkan texture property
  SDL_PropertiesID texProps = SDL_GetTextureProperties(sdlTexture);
  if (texProps) {
    uint64_t vkImage = static_cast<uint64_t>(SDL_GetNumberProperty(
        texProps, SDL_PROP_TEXTURE_VULKAN_TEXTURE_NUMBER, 0));
    std::cout << "Verification - VkImage from SDL_Texture: 0x" << std::hex
              << vkImage << std::dec << std::endl;

    void *gpuTexPtr = SDL_GetPointerProperty(
        texProps, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr);
    std::cout << "Verification - GPU texture pointer: " << gpuTexPtr
              << std::endl;
  } else {
    std::cerr << "Warning: Failed to get texture properties for verification"
              << std::endl;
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

  std::cout << "Creating SDL_Texture from native VkImage handle" << std::endl;

  // NEW APPROACH: Import VkImage into SDL_Texture using
  // SDL_PROP_TEXTURE_CREATE_VULKAN_TEXTURE_NUMBER Based on:
  // https://github.com/libsdl-org/SDL/issues/14254
  SDL_PropertiesID props = SDL_CreateProperties();

  // Set texture dimensions
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,
                        desc.width);
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,
                        desc.height);

  // Set pixel format based on texture format
  SDL_PixelFormat pixelFormat = SDL_PIXELFORMAT_RGBA8888;
  switch (desc.format) {
  case PhGpuTextureFormat::RGBA8:
    pixelFormat = SDL_PIXELFORMAT_RGBA8888;
    break;
  case PhGpuTextureFormat::BGRA8:
    pixelFormat = SDL_PIXELFORMAT_BGRA8888;
    break;
  default:
    std::cout << "Warning: Unsupported format, using RGBA8888" << std::endl;
    break;
  }
  SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,
                        pixelFormat);

  // Set texture access - SDL_TEXTUREACCESS_TARGET for render target
  if (hasFlag(desc.usage, PhGpuTextureUsage::ColorTarget)) {
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,
                          SDL_TEXTUREACCESS_TARGET);
    std::cout << "Setting SDL_TEXTUREACCESS_TARGET for render target usage"
              << std::endl;
  }

  // Set native texture handle based on type
  switch (type) {
  case PhGpuNativeTextureType::Vulkan:
    std::cout << "Importing VkImage handle: 0x" << std::hex << nativeHandle
              << std::dec << std::endl;
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_VULKAN_TEXTURE_NUMBER,
                          nativeHandle);
    // Set VkImageLayout - Qt RHI typically uses UNDEFINED or
    // COLOR_ATTACHMENT_OPTIMAL
    SDL_SetNumberProperty(props, SDL_PROP_TEXTURE_CREATE_VULKAN_LAYOUT_NUMBER,
                          0); // VK_IMAGE_LAYOUT_UNDEFINED
    std::cout << "Using VK_IMAGE_LAYOUT_UNDEFINED (0)" << std::endl;
    break;
  case PhGpuNativeTextureType::D3D12:
    std::cout << "Importing D3D12 resource handle: 0x" << std::hex
              << nativeHandle << std::dec << std::endl;
    SDL_SetPointerProperty(props, SDL_PROP_TEXTURE_CREATE_D3D12_TEXTURE_POINTER,
                           reinterpret_cast<void *>(nativeHandle));
    break;
  case PhGpuNativeTextureType::Metal:
    std::cout << "Importing Metal texture handle: 0x" << std::hex
              << nativeHandle << std::dec << std::endl;
    SDL_SetPointerProperty(props,
                           SDL_PROP_TEXTURE_CREATE_METAL_PIXELBUFFER_POINTER,
                           reinterpret_cast<void *>(nativeHandle));
    break;
  }

  // Create SDL_Texture from native handle
  SDL_Texture *sdlTexture =
      SDL_CreateTextureWithProperties(_impl->renderer, props);
  SDL_DestroyProperties(props);

  if (!sdlTexture) {
    std::cerr << "Error: Failed to import native handle into SDL_Texture: "
              << SDL_GetError() << std::endl;
    return nullptr;
  }
  std::cout << "SDL_Texture created from native handle: " << sdlTexture
            << std::endl;

  // Try to get SDL_GPUTexture from the SDL_Texture
  SDL_PropertiesID texProps = SDL_GetTextureProperties(sdlTexture);
  SDL_GPUTexture *gpuTexture = nullptr;

  if (texProps) {
    void *gpuTexPtr = SDL_GetPointerProperty(
        texProps, SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER, nullptr);
    if (gpuTexPtr) {
      gpuTexture = static_cast<SDL_GPUTexture *>(gpuTexPtr);
      std::cout << "Retrieved SDL_GPUTexture from SDL_Texture: " << gpuTexture
                << std::endl;
    } else {
      std::cout << "SDL_PROP_TEXTURE_GPU_TEXTURE_POINTER not available - "
                   "texture is not backed by GPU renderer"
                << std::endl;
    }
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

  // Wait for GPU to finish rendering (important for texture sharing with Qt
  // RHI)
  SDL_WaitForGPUIdle(_impl->device);

  // Invalidate the command buffer after submission
  commandBuffer.invalidate();

  return result;
}

bool PhGpuDevice::downloadTexture(PhGpuCommandBuffer &commandBuffer,
                                  const PhGpuTexture &texture,
                                  void *destination) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return false;
  }

  if (!commandBuffer.isValid()) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return false;
  }

  if (!texture.isValid()) {
    std::cerr << "Error: Texture is not valid." << std::endl;
    return false;
  }

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());
  auto *gpuTexture = static_cast<SDL_GPUTexture *>(texture.nativeTexture());

  // Create transfer buffer for download
  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  transferInfo.size =
      texture.width() * texture.height() * 4; // RGBA8 = 4 bytes per pixel

  SDL_GPUTransferBuffer *transferBuffer =
      SDL_CreateGPUTransferBuffer(_impl->device, &transferInfo);

  if (!transferBuffer) {
    std::cerr << "Error: Failed to create transfer buffer: " << SDL_GetError()
              << std::endl;
    return false;
  }

  // Download texture to transfer buffer
  SDL_GPUTextureTransferInfo transferDst{};
  transferDst.transfer_buffer = transferBuffer;
  transferDst.offset = 0;

  SDL_GPUTextureRegion textureRegion{};
  textureRegion.texture = gpuTexture;
  textureRegion.x = 0;
  textureRegion.y = 0;
  textureRegion.z = 0;
  textureRegion.w = texture.width();
  textureRegion.h = texture.height();
  textureRegion.d = 1;
  textureRegion.mip_level = 0;
  textureRegion.layer = 0;

  // Begin copy pass for texture download
  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass) {
    std::cerr << "Error: Failed to begin copy pass: " << SDL_GetError()
              << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  SDL_DownloadFromGPUTexture(copyPass, &textureRegion, &transferDst);

  SDL_EndGPUCopyPass(copyPass);

  // Submit command buffer to execute download
  // Note: This invalidates the command buffer
  bool submitResult = SDL_SubmitGPUCommandBuffer(sdlCmdBuffer);
  if (!submitResult) {
    std::cerr << "Error: Failed to submit download command buffer: "
              << SDL_GetError() << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  // Wait for GPU to finish download
  SDL_WaitForGPUIdle(_impl->device);

  // Map transfer buffer to CPU memory (this should be instant now)
  void *mappedData =
      SDL_MapGPUTransferBuffer(_impl->device, transferBuffer, false);
  if (!mappedData) {
    std::cerr << "Error: Failed to map transfer buffer: " << SDL_GetError()
              << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  // Copy data to destination
  std::memcpy(destination, mappedData, transferInfo.size);

  // Unmap and release transfer buffer
  SDL_UnmapGPUTransferBuffer(_impl->device, transferBuffer);
  SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);

  // Mark command buffer as invalid since we submitted it internally
  commandBuffer.invalidate();

  std::cout << "Texture downloaded successfully: " << texture.width() << "x"
            << texture.height() << std::endl;

  return true;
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
