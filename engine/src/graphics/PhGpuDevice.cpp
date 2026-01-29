#include "PhGpuDevice.hpp"
#include "PhByteArray.hpp"
#include "PhGpuBuffer.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuPipeline.hpp"
#include "PhGpuShader.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <SDL3/SDL_version.h>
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
  bool initialized = false;
};

PhGpuDevice::PhGpuDevice() : _impl(std::make_unique<Impl>()) {}

PhGpuDevice::~PhGpuDevice() { finalize(); }

bool PhGpuDevice::initialize(bool enableValidation) {
  if (_impl->initialized) {
    std::cerr << "Error: PhGpuDevice already initialized." << std::endl;
    return false;
  }

  _impl->device = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV,
                                      enableValidation, nullptr);

  if (!_impl->device) {
    std::cerr << "Error: Failed to create GPU device: " << SDL_GetError()
              << std::endl;
    return false;
  }

  _impl->initialized = true;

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

std::unique_ptr<PhGpuTexture> PhGpuDevice::newTexture() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto texture = std::make_unique<PhGpuTexture>();
  // Initialize with device but no texture handle
  texture->initInternal(_impl->device, nullptr, PhGpuTextureDesc{});
  return texture;
}

std::unique_ptr<PhGpuBuffer> PhGpuDevice::newBuffer() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto buffer = std::make_unique<PhGpuBuffer>();
  buffer->initInternal(_impl->device, nullptr, PhGpuBufferDesc{});
  return buffer;
}

std::unique_ptr<PhGpuShader> PhGpuDevice::newShader() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto shader = std::make_unique<PhGpuShader>();
  shader->initInternal(_impl->device, nullptr, nullptr);
  return shader;
}

std::unique_ptr<PhGpuShader> PhGpuDevice::createShaderFromSpirv(
    const PhByteArray &vertexSpirv, const PhByteArray &fragmentSpirv,
    const char *vertexEntryPoint, const char *fragmentEntryPoint) {
  auto shader = newShader();
  if (!shader) {
    return nullptr;
  }

  shader->setVertexSpirv(vertexSpirv, vertexEntryPoint);
  shader->setFragmentSpirv(fragmentSpirv, fragmentEntryPoint);

  if (!shader->create()) {
    return nullptr;
  }

  return shader;
}

std::unique_ptr<PhGpuShader> PhGpuDevice::createShaderFromSpirvFiles(
    const std::string &vertexPath, const std::string &fragmentPath,
    const char *vertexEntryPoint, const char *fragmentEntryPoint) {
  // Load vertex shader file
  size_t vertexSize;
  void *vertexCode = SDL_LoadFile(vertexPath.c_str(), &vertexSize);
  if (!vertexCode) {
    std::cerr << "Error: Failed to load vertex shader file: " << vertexPath
              << " - " << SDL_GetError() << std::endl;
    return nullptr;
  }

  // Load fragment shader file
  size_t fragmentSize;
  void *fragmentCode = SDL_LoadFile(fragmentPath.c_str(), &fragmentSize);
  if (!fragmentCode) {
    std::cerr << "Error: Failed to load fragment shader file: " << fragmentPath
              << " - " << SDL_GetError() << std::endl;
    SDL_free(vertexCode);
    return nullptr;
  }

  // Create PhByteArrays from loaded data
  PhByteArray vertexSpirv(static_cast<const uint8_t *>(vertexCode), vertexSize);
  PhByteArray fragmentSpirv(static_cast<const uint8_t *>(fragmentCode),
                            fragmentSize);

  SDL_free(vertexCode);
  SDL_free(fragmentCode);

  // Use new pattern
  auto shader = newShader();
  if (!shader) {
    return nullptr;
  }

  shader->setVertexSpirv(vertexSpirv, vertexEntryPoint);
  shader->setFragmentSpirv(fragmentSpirv, fragmentEntryPoint);

  if (!shader->create()) {
    return nullptr;
  }

  return shader;
}

std::unique_ptr<PhGpuPipeline> PhGpuDevice::newPipeline() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuDevice not initialized." << std::endl;
    return nullptr;
  }
  auto pipeline = std::make_unique<PhGpuPipeline>();
  pipeline->initInternal(_impl->device, nullptr);
  return pipeline;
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

void *PhGpuDevice::nativeDevice() const { return _impl->device; }

PH_REGISTRATION {
  PhType<PhGpuDevice>("PhGpuDevice")
      .constructor<>()
      .method("initialize", &PhGpuDevice::initialize)
      .method("finalize", &PhGpuDevice::finalize)
      .method("isInitialized", &PhGpuDevice::isInitialized)
      .method("getDeviceName", &PhGpuDevice::getDeviceName)
      .method("getDriverName", &PhGpuDevice::getDriverName);
}
