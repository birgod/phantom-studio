#include "PhGpuDevice.hpp"
#include "PhByteArray.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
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

SDL_GPUBufferUsageFlags convertBufferUsage(PhGpuBufferType type) {
  switch (type) {
  case PhGpuBufferType::Vertex:
    return SDL_GPU_BUFFERUSAGE_VERTEX;
  case PhGpuBufferType::Index:
    return SDL_GPU_BUFFERUSAGE_INDEX;
  case PhGpuBufferType::Uniform:
    return SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
  case PhGpuBufferType::Storage:
    return SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
           SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
  default:
    return SDL_GPU_BUFFERUSAGE_VERTEX;
  }
}

SDL_GPUVertexElementFormat convertVertexFormat(PhGpuVertexFormat format) {
  switch (format) {
  case PhGpuVertexFormat::Float:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT;
  case PhGpuVertexFormat::Float2:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
  case PhGpuVertexFormat::Float3:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
  case PhGpuVertexFormat::Float4:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4;
  case PhGpuVertexFormat::Byte4Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_BYTE4_NORM;
  case PhGpuVertexFormat::UByte4Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_UBYTE4_NORM;
  case PhGpuVertexFormat::Short2:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT2;
  case PhGpuVertexFormat::Short2Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT2_NORM;
  case PhGpuVertexFormat::Short4:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT4;
  case PhGpuVertexFormat::Short4Norm:
    return SDL_GPU_VERTEXELEMENTFORMAT_SHORT4_NORM;
  default:
    return SDL_GPU_VERTEXELEMENTFORMAT_FLOAT3;
  }
}

SDL_GPUVertexInputRate convertVertexInputRate(PhGpuVertexInputRate rate) {
  switch (rate) {
  case PhGpuVertexInputRate::Vertex:
    return SDL_GPU_VERTEXINPUTRATE_VERTEX;
  case PhGpuVertexInputRate::Instance:
    return SDL_GPU_VERTEXINPUTRATE_INSTANCE;
  default:
    return SDL_GPU_VERTEXINPUTRATE_VERTEX;
  }
}

SDL_GPUPrimitiveType convertPrimitiveTopology(PhGpuPrimitiveTopology topology) {
  switch (topology) {
  case PhGpuPrimitiveTopology::TriangleList:
    return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  case PhGpuPrimitiveTopology::TriangleStrip:
    return SDL_GPU_PRIMITIVETYPE_TRIANGLESTRIP;
  case PhGpuPrimitiveTopology::LineList:
    return SDL_GPU_PRIMITIVETYPE_LINELIST;
  case PhGpuPrimitiveTopology::LineStrip:
    return SDL_GPU_PRIMITIVETYPE_LINESTRIP;
  case PhGpuPrimitiveTopology::PointList:
    return SDL_GPU_PRIMITIVETYPE_POINTLIST;
  default:
    return SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
  }
}

SDL_GPUBlendFactor convertBlendFactor(PhGpuBlendFactor factor) {
  switch (factor) {
  case PhGpuBlendFactor::Zero:
    return SDL_GPU_BLENDFACTOR_ZERO;
  case PhGpuBlendFactor::One:
    return SDL_GPU_BLENDFACTOR_ONE;
  case PhGpuBlendFactor::SrcColor:
    return SDL_GPU_BLENDFACTOR_SRC_COLOR;
  case PhGpuBlendFactor::OneMinusSrcColor:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
  case PhGpuBlendFactor::DstColor:
    return SDL_GPU_BLENDFACTOR_DST_COLOR;
  case PhGpuBlendFactor::OneMinusDstColor:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR;
  case PhGpuBlendFactor::SrcAlpha:
    return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
  case PhGpuBlendFactor::OneMinusSrcAlpha:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
  case PhGpuBlendFactor::DstAlpha:
    return SDL_GPU_BLENDFACTOR_DST_ALPHA;
  case PhGpuBlendFactor::OneMinusDstAlpha:
    return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
  default:
    return SDL_GPU_BLENDFACTOR_ZERO;
  }
}

SDL_GPUBlendOp convertBlendOp(PhGpuBlendOp op) {
  switch (op) {
  case PhGpuBlendOp::Add:
    return SDL_GPU_BLENDOP_ADD;
  case PhGpuBlendOp::Subtract:
    return SDL_GPU_BLENDOP_SUBTRACT;
  case PhGpuBlendOp::ReverseSubtract:
    return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
  case PhGpuBlendOp::Min:
    return SDL_GPU_BLENDOP_MIN;
  case PhGpuBlendOp::Max:
    return SDL_GPU_BLENDOP_MAX;
  default:
    return SDL_GPU_BLENDOP_ADD;
  }
}

SDL_GPUColorComponentFlags convertColorWriteMask(PhGpuColorComponent mask) {
  SDL_GPUColorComponentFlags flags = 0;
  // Use bitwise check - assuming hasFlag works or doing manual cast check
  uint8_t m = static_cast<uint8_t>(mask);
  if (m & static_cast<uint8_t>(PhGpuColorComponent::R)) {
    flags |= SDL_GPU_COLORCOMPONENT_R;
  }
  if (m & static_cast<uint8_t>(PhGpuColorComponent::G)) {
    flags |= SDL_GPU_COLORCOMPONENT_G;
  }
  if (m & static_cast<uint8_t>(PhGpuColorComponent::B)) {
    flags |= SDL_GPU_COLORCOMPONENT_B;
  }
  if (m & static_cast<uint8_t>(PhGpuColorComponent::A)) {
    flags |= SDL_GPU_COLORCOMPONENT_A;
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

std::unique_ptr<PhGpuBuffer>
PhGpuDevice::createBuffer(const PhGpuBufferDesc &desc) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  if (desc.size == 0) {
    std::cerr << "Error: Buffer size cannot be zero." << std::endl;
    return nullptr;
  }

  SDL_GPUBufferCreateInfo createInfo{};
  createInfo.usage = convertBufferUsage(desc.type);
  createInfo.size = desc.size;

  SDL_GPUBuffer *sdlBuffer = SDL_CreateGPUBuffer(_impl->device, &createInfo);
  if (!sdlBuffer) {
    std::cerr << "Error: Failed to create buffer: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  auto buffer = std::make_unique<PhGpuBuffer>();
  buffer->initInternal(_impl->device, sdlBuffer, desc);

  return buffer;
}

std::unique_ptr<PhGpuBuffer>
PhGpuDevice::createBuffer(const PhGpuBufferDesc &desc,
                          const PhByteArray &initialData) {
  if (initialData.size() != desc.size) {
    std::cerr << "Error: Initial data size (" << initialData.size()
              << ") does not match buffer size (" << desc.size << ")."
              << std::endl;
    return nullptr;
  }

  auto buffer = createBuffer(desc);
  if (!buffer) {
    return nullptr;
  }

  if (!updateBuffer(*buffer, initialData, 0)) {
    std::cerr << "Error: Failed to upload initial data to buffer." << std::endl;
    return nullptr;
  }

  return buffer;
}

bool PhGpuDevice::updateBuffer(PhGpuBuffer &buffer, const PhByteArray &data,
                               uint32_t offset) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return false;
  }

  if (!buffer.isValid()) {
    std::cerr << "Error: Buffer is not valid." << std::endl;
    return false;
  }

  if (data.empty()) {
    std::cerr << "Error: Data is empty." << std::endl;
    return false;
  }

  if (offset + data.size() > buffer.size()) {
    std::cerr << "Error: Data size + offset exceeds buffer size." << std::endl;
    return false;
  }

  // Create transfer buffer for upload
  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  transferInfo.size = data.size();

  SDL_GPUTransferBuffer *transferBuffer =
      SDL_CreateGPUTransferBuffer(_impl->device, &transferInfo);

  if (!transferBuffer) {
    std::cerr << "Error: Failed to create transfer buffer: " << SDL_GetError()
              << std::endl;
    return false;
  }

  // Map transfer buffer and copy data
  void *mappedData =
      SDL_MapGPUTransferBuffer(_impl->device, transferBuffer, false);
  if (!mappedData) {
    std::cerr << "Error: Failed to map transfer buffer: " << SDL_GetError()
              << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  std::memcpy(mappedData, data.data(), data.size());
  SDL_UnmapGPUTransferBuffer(_impl->device, transferBuffer);

  // Acquire command buffer for upload
  SDL_GPUCommandBuffer *cmdBuffer = SDL_AcquireGPUCommandBuffer(_impl->device);
  if (!cmdBuffer) {
    std::cerr << "Error: Failed to acquire command buffer for buffer upload: "
              << SDL_GetError() << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  // Begin copy pass
  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(cmdBuffer);
  if (!copyPass) {
    std::cerr << "Error: Failed to begin copy pass: " << SDL_GetError()
              << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  // Upload from transfer buffer to GPU buffer
  SDL_GPUTransferBufferLocation transferSrc{};
  transferSrc.transfer_buffer = transferBuffer;
  transferSrc.offset = 0;

  SDL_GPUBufferRegion bufferDst{};
  bufferDst.buffer = static_cast<SDL_GPUBuffer *>(buffer.nativeBuffer());
  bufferDst.offset = offset;
  bufferDst.size = data.size();

  SDL_UploadToGPUBuffer(copyPass, &transferSrc, &bufferDst, false);

  SDL_EndGPUCopyPass(copyPass);

  // Submit command buffer
  bool submitResult = SDL_SubmitGPUCommandBuffer(cmdBuffer);
  if (!submitResult) {
    std::cerr << "Error: Failed to submit upload command buffer: "
              << SDL_GetError() << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  // Wait for upload to complete
  SDL_WaitForGPUIdle(_impl->device);

  // Release transfer buffer
  SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);

  return true;
}

std::unique_ptr<PhGpuShader> PhGpuDevice::createShaderFromSpirv(
    const PhByteArray &vertexSpirv, const PhByteArray &fragmentSpirv,
    const char *vertexEntryPoint, const char *fragmentEntryPoint) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  if (vertexSpirv.empty()) {
    std::cerr << "Error: Vertex shader SPIR-V is empty." << std::endl;
    return nullptr;
  }

  if (fragmentSpirv.empty()) {
    std::cerr << "Error: Fragment shader SPIR-V is empty." << std::endl;
    return nullptr;
  }

  // Create vertex shader
  SDL_GPUShaderCreateInfo vertexCreateInfo{};
  vertexCreateInfo.code = vertexSpirv.data();
  vertexCreateInfo.code_size = vertexSpirv.size();
  vertexCreateInfo.entrypoint = vertexEntryPoint;
  vertexCreateInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
  vertexCreateInfo.stage = SDL_GPU_SHADERSTAGE_VERTEX;
  vertexCreateInfo.num_samplers = 0;
  vertexCreateInfo.num_storage_textures = 0;
  vertexCreateInfo.num_storage_buffers = 0;
  vertexCreateInfo.num_uniform_buffers = 0;

  SDL_GPUShader *vertexShader =
      SDL_CreateGPUShader(_impl->device, &vertexCreateInfo);
  if (!vertexShader) {
    std::cerr << "Error: Failed to create vertex shader: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  // Create fragment shader
  SDL_GPUShaderCreateInfo fragmentCreateInfo{};
  fragmentCreateInfo.code = fragmentSpirv.data();
  fragmentCreateInfo.code_size = fragmentSpirv.size();
  fragmentCreateInfo.entrypoint = fragmentEntryPoint;
  fragmentCreateInfo.format = SDL_GPU_SHADERFORMAT_SPIRV;
  fragmentCreateInfo.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
  fragmentCreateInfo.num_samplers = 0;
  fragmentCreateInfo.num_storage_textures = 0;
  fragmentCreateInfo.num_storage_buffers = 0;
  fragmentCreateInfo.num_uniform_buffers = 0;

  SDL_GPUShader *fragmentShader =
      SDL_CreateGPUShader(_impl->device, &fragmentCreateInfo);
  if (!fragmentShader) {
    std::cerr << "Error: Failed to create fragment shader: " << SDL_GetError()
              << std::endl;
    SDL_ReleaseGPUShader(_impl->device, vertexShader);
    return nullptr;
  }

  auto shader = std::make_unique<PhGpuShader>();
  shader->initInternal(_impl->device, vertexShader, fragmentShader);

  return shader;
}

std::unique_ptr<PhGpuPipeline>
PhGpuDevice::createGraphicsPipeline(const PhGpuGraphicsPipelineDesc &desc) {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }

  if (!desc.shader || !desc.shader->isValid()) {
    std::cerr << "Error: Invalid shader for pipeline." << std::endl;
    return nullptr;
  }

  SDL_GPUGraphicsPipelineCreateInfo createInfo{};

  // Vertex shader
  createInfo.vertex_shader =
      static_cast<SDL_GPUShader *>(desc.shader->nativeVertexShader());

  // Fragment shader
  createInfo.fragment_shader =
      static_cast<SDL_GPUShader *>(desc.shader->nativeFragmentShader());

  // Vertex input state
  std::vector<SDL_GPUVertexAttribute> vertexAttributes;
  for (const auto &attr : desc.vertexAttributes) {
    SDL_GPUVertexAttribute sdlAttr{};
    sdlAttr.location = attr.location;
    sdlAttr.buffer_slot = attr.binding;
    sdlAttr.format = convertVertexFormat(attr.format);
    sdlAttr.offset = attr.offset;
    vertexAttributes.push_back(sdlAttr);
  }

  std::vector<SDL_GPUVertexBufferDescription> vertexBindings;
  for (const auto &binding : desc.vertexBindings) {
    SDL_GPUVertexBufferDescription sdlBinding{};
    sdlBinding.slot = binding.binding;
    sdlBinding.pitch = binding.stride;
    sdlBinding.input_rate = convertVertexInputRate(binding.inputRate);
    sdlBinding.instance_step_rate = 0;
    vertexBindings.push_back(sdlBinding);
  }

  SDL_GPUVertexInputState vertexInputState{};
  vertexInputState.vertex_buffer_descriptions = vertexBindings.data();
  vertexInputState.num_vertex_buffers = vertexBindings.size();
  vertexInputState.vertex_attributes = vertexAttributes.data();
  vertexInputState.num_vertex_attributes = vertexAttributes.size();

  createInfo.vertex_input_state = vertexInputState;

  // Primitive type
  createInfo.primitive_type = convertPrimitiveTopology(desc.topology);

  // Rasterizer state
  SDL_GPURasterizerState rasterizerState{};
  rasterizerState.fill_mode = SDL_GPU_FILLMODE_FILL;
  rasterizerState.cull_mode =
      desc.cullMode ? SDL_GPU_CULLMODE_BACK : SDL_GPU_CULLMODE_NONE;
  rasterizerState.front_face = desc.frontFaceCounterClockwise
                                   ? SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE
                                   : SDL_GPU_FRONTFACE_CLOCKWISE;
  rasterizerState.depth_bias_constant_factor = 0.0f;
  rasterizerState.depth_bias_clamp = 0.0f;
  rasterizerState.depth_bias_slope_factor = 0.0f;
  rasterizerState.enable_depth_bias = false;
  rasterizerState.enable_depth_clip = desc.depthClampEnable;

  createInfo.rasterizer_state = rasterizerState;

  // Depth/Stencil state
  SDL_GPUDepthStencilState depthStencilState{};
  depthStencilState.enable_depth_test = desc.depthTestEnable;
  depthStencilState.enable_depth_write = desc.depthWriteEnable;
  depthStencilState.compare_op = SDL_GPU_COMPAREOP_LESS;
  depthStencilState.enable_stencil_test = false;

  createInfo.depth_stencil_state = depthStencilState;

  // Multisample state
  SDL_GPUMultisampleState multisampleState{};
  multisampleState.sample_count = SDL_GPU_SAMPLECOUNT_1;
  multisampleState.sample_mask = 0xFFFFFFFF;

  createInfo.multisample_state = multisampleState;

  // Color attachment formats
  std::vector<SDL_GPUTextureFormat> formats;
  if (!desc.colorAttachmentFormats.empty()) {
    for (uint32_t format : desc.colorAttachmentFormats) {
      formats.push_back(static_cast<SDL_GPUTextureFormat>(format));
    }
  } else {
    // Default to RGBA8
    for (uint32_t i = 0; i < desc.colorAttachmentCount; ++i) {
      formats.push_back(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM);
    }
  }

  // Blend state
  SDL_GPUColorTargetBlendState blendState{};
  blendState.enable_blend = desc.blendEnable;
  blendState.src_color_blendfactor =
      convertBlendFactor(desc.srcColorBlendFactor);
  blendState.dst_color_blendfactor =
      convertBlendFactor(desc.dstColorBlendFactor);
  blendState.color_blend_op = convertBlendOp(desc.colorBlendOp);
  blendState.src_alpha_blendfactor =
      convertBlendFactor(desc.srcAlphaBlendFactor);
  blendState.dst_alpha_blendfactor =
      convertBlendFactor(desc.dstAlphaBlendFactor);
  blendState.alpha_blend_op = convertBlendOp(desc.alphaBlendOp);
  blendState.color_write_mask = convertColorWriteMask(desc.colorWriteMask);

  // Color target descriptions
  std::vector<SDL_GPUColorTargetDescription> colorTargetDescs;
  for (uint32_t i = 0; i < desc.colorAttachmentCount; ++i) {
    SDL_GPUColorTargetDescription colorTargetDesc{};
    colorTargetDesc.format = formats[i];
    colorTargetDesc.blend_state = blendState;
    colorTargetDescs.push_back(colorTargetDesc);
  }

  createInfo.target_info.color_target_descriptions = colorTargetDescs.data();
  createInfo.target_info.num_color_targets = colorTargetDescs.size();
  createInfo.target_info.has_depth_stencil_target = false;

  // Debug output
  std::cout << "Creating graphics pipeline with:" << std::endl;
  std::cout << "  Vertex attributes: " << vertexAttributes.size() << std::endl;
  std::cout << "  Vertex bindings: " << vertexBindings.size() << std::endl;
  std::cout << "  Color targets: " << colorTargetDescs.size() << std::endl;
  std::cout << "  Primitive type: "
            << static_cast<int>(createInfo.primitive_type) << std::endl;

  // Create pipeline
  SDL_GPUGraphicsPipeline *pipeline =
      SDL_CreateGPUGraphicsPipeline(_impl->device, &createInfo);

  if (!pipeline) {
    std::cerr << "Error: Failed to create graphics pipeline: " << SDL_GetError()
              << std::endl;
    return nullptr;
  }

  std::cout << "Graphics pipeline created successfully" << std::endl;

  auto pipelineObj = std::make_unique<PhGpuPipeline>();
  pipelineObj->initInternal(_impl->device, pipeline);

  return pipelineObj;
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
