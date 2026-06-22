#include "PhGpuTexture.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhGpuDevice.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL.h>
#include <SDL3/SDL_gpu.h>
#include <cstring>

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

struct PhGpuTexture::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUTexture *texture = nullptr;
  PhGpuTextureDesc desc;

  // Double-buffered, pipelined readback: each download() submits the current
  // frame's copy without waiting and returns the *previous* frame's pixels (its
  // GPU copy is finished by now, so the fence wait is essentially free). This
  // keeps the GPU->CPU stall off the render loop's critical path at a cost of
  // one frame of latency. A slot's `fence` is non-null while its readback is in
  // flight; the two slots ping-pong so a slot being read is never the one being
  // written.
  struct DownloadSlot {
    SDL_GPUTransferBuffer *buffer = nullptr;
    uint32_t size = 0;
    SDL_GPUFence *fence = nullptr;
  };
  DownloadSlot downloadSlots[2];
  int downloadIndex = 0;
};

PhGpuTexture::PhGpuTexture() : _impl(std::make_unique<Impl>()) {}

PhGpuTexture::~PhGpuTexture() { destroy(); }

PhGpuTexture::PhGpuTexture(PhGpuTexture &&) noexcept = default;
PhGpuTexture &PhGpuTexture::operator=(PhGpuTexture &&) noexcept = default;

void PhGpuTexture::destroy() {
  if (_impl->device) {
    for (auto &slot : _impl->downloadSlots) {
      if (slot.fence)
        SDL_ReleaseGPUFence(_impl->device, slot.fence);
      if (slot.buffer)
        SDL_ReleaseGPUTransferBuffer(_impl->device, slot.buffer);
      slot = {};
    }
  }
  if (_impl->texture && _impl->device) {
    SDL_ReleaseGPUTexture(_impl->device, _impl->texture);
    _impl->texture = nullptr;
  }
  _impl->device = nullptr;
}

bool PhGpuTexture::isValid() const { return _impl->texture != nullptr; }

PhGpuTextureType PhGpuTexture::type() const { return _impl->desc.type; }

PhGpuTextureFormat PhGpuTexture::format() const { return _impl->desc.format; }

PhGpuTextureUsage PhGpuTexture::usage() const { return _impl->desc.usage; }

uint32_t PhGpuTexture::width() const { return _impl->desc.width; }

uint32_t PhGpuTexture::height() const { return _impl->desc.height; }

uint32_t PhGpuTexture::depthOrLayers() const {
  return _impl->desc.depthOrLayers;
}

uint32_t PhGpuTexture::mipLevels() const { return _impl->desc.mipLevels; }

PhGpuSampleCount PhGpuTexture::sampleCount() const {
  return _impl->desc.sampleCount;
}

void PhGpuTexture::setFormat(PhGpuTextureFormat format) {
  _impl->desc.format = format;
}

void PhGpuTexture::setSize(uint32_t width, uint32_t height,
                           uint32_t depthOrLayers) {
  _impl->desc.width = width;
  _impl->desc.height = height;
  _impl->desc.depthOrLayers = depthOrLayers;
}

void PhGpuTexture::setUsage(PhGpuTextureUsage usage) {
  _impl->desc.usage = usage;
}

void PhGpuTexture::setType(PhGpuTextureType type) { _impl->desc.type = type; }

void PhGpuTexture::setMipLevels(uint32_t levels) {
  _impl->desc.mipLevels = levels;
}

void PhGpuTexture::setSampleCount(PhGpuSampleCount count) {
  _impl->desc.sampleCount = count;
}

bool PhGpuTexture::create() {
  if (!_impl->device)
    return false;

  if (_impl->texture)
    return false;

  SDL_GPUTextureCreateInfo createInfo{};
  createInfo.type = convertTextureType(_impl->desc.type);
  createInfo.format = convertTextureFormat(_impl->desc.format);
  createInfo.usage = convertTextureUsage(_impl->desc.usage);
  createInfo.width = _impl->desc.width;
  createInfo.height = _impl->desc.height;
  createInfo.layer_count_or_depth = _impl->desc.depthOrLayers;
  createInfo.num_levels = _impl->desc.mipLevels;
  createInfo.sample_count = static_cast<SDL_GPUSampleCount>(
      static_cast<uint8_t>(_impl->desc.sampleCount));

  _impl->texture = SDL_CreateGPUTexture(_impl->device, &createInfo);

  if (!_impl->texture)
    return false;

  return true;
}

void PhGpuTexture::initInternal(void *device, void *texture,
                                const PhGpuTextureDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
}

bool PhGpuTexture::uploadFromImage(PhGpuCommandBuffer &commandBuffer,
                                   const PhImage &image) {
  if (!_impl->device || !_impl->texture)
    return false;

  if (!commandBuffer.isValid())
    return false;

  if (!image.isValid())
    return false;

  if (static_cast<uint32_t>(image.width()) != _impl->desc.width ||
      static_cast<uint32_t>(image.height()) != _impl->desc.height)
    return false;

  int gpuBytesPerPixel = 4;
  switch (_impl->desc.format) {
  case PhGpuTextureFormat::R8:
    gpuBytesPerPixel = 1;
    break;
  case PhGpuTextureFormat::RG8:
    gpuBytesPerPixel = 2;
    break;
  case PhGpuTextureFormat::RGBA8:
  case PhGpuTextureFormat::BGRA8:
    gpuBytesPerPixel = 4;
    break;
  default:
    break;
  }

  size_t dataSize = image.width() * image.height() * gpuBytesPerPixel;

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
  transferInfo.size = dataSize;

  SDL_GPUTransferBuffer *transferBuffer =
      SDL_CreateGPUTransferBuffer(_impl->device, &transferInfo);

  if (!transferBuffer)
    return false;

  void *mappedData =
      SDL_MapGPUTransferBuffer(_impl->device, transferBuffer, false);
  if (!mappedData) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  if (image.format() == PhImage::Format::RGB8 &&
      _impl->desc.format == PhGpuTextureFormat::RGBA8) {
    const uint8_t *src = image.data();
    uint8_t *dst = static_cast<uint8_t *>(mappedData);
    for (int i = 0; i < image.width() * image.height(); ++i) {
      dst[i * 4 + 0] = src[i * 3 + 0];
      dst[i * 4 + 1] = src[i * 3 + 1];
      dst[i * 4 + 2] = src[i * 3 + 2];
      dst[i * 4 + 3] = 255;
    }
  } else {
    std::memcpy(mappedData, image.data(),
                std::min(dataSize, image.totalBytes()));
  }
  SDL_UnmapGPUTransferBuffer(_impl->device, transferBuffer);

  SDL_GPUTextureTransferInfo transferSrc{};
  transferSrc.transfer_buffer = transferBuffer;
  transferSrc.offset = 0;

  SDL_GPUTextureRegion textureRegion{};
  textureRegion.texture = _impl->texture;
  textureRegion.x = 0;
  textureRegion.y = 0;
  textureRegion.z = 0;
  textureRegion.w = _impl->desc.width;
  textureRegion.h = _impl->desc.height;
  textureRegion.d = 1;
  textureRegion.mip_level = 0;
  textureRegion.layer = 0;

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  SDL_UploadToGPUTexture(copyPass, &transferSrc, &textureRegion, false);

  SDL_EndGPUCopyPass(copyPass);

  SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);

  return true;
}

bool PhGpuTexture::download(PhGpuCommandBuffer &commandBuffer,
                            void *destination) {
  if (!_impl->device || !_impl->texture)
    return false;

  if (!commandBuffer.isValid())
    return false;

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  const uint32_t size = _impl->desc.width * _impl->desc.height * 4;

  // --- Submit this frame's readback into the current slot (no wait) ---
  Impl::DownloadSlot &cur = _impl->downloadSlots[_impl->downloadIndex];
  if (cur.buffer && cur.size != size) {
    SDL_ReleaseGPUTransferBuffer(_impl->device, cur.buffer);
    cur.buffer = nullptr;
    cur.size = 0;
  }
  if (!cur.buffer) {
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = size;
    cur.buffer = SDL_CreateGPUTransferBuffer(_impl->device, &transferInfo);
    if (!cur.buffer)
      return false;
    cur.size = size;
  }

  SDL_GPUTextureTransferInfo transferDst{};
  transferDst.transfer_buffer = cur.buffer;
  transferDst.offset = 0;

  SDL_GPUTextureRegion textureRegion{};
  textureRegion.texture = _impl->texture;
  textureRegion.x = 0;
  textureRegion.y = 0;
  textureRegion.z = 0;
  textureRegion.w = _impl->desc.width;
  textureRegion.h = _impl->desc.height;
  textureRegion.d = 1;
  textureRegion.mip_level = 0;
  textureRegion.layer = 0;

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(sdlCmdBuffer);
  if (!copyPass)
    return false;
  SDL_DownloadFromGPUTexture(copyPass, &textureRegion, &transferDst);
  SDL_EndGPUCopyPass(copyPass);

  SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(sdlCmdBuffer);
  if (!fence)
    return false;
  cur.fence = fence;
  commandBuffer.invalidate();

  // --- Resolve the previous frame's readback (its copy is already done, so the
  // fence wait is essentially free) into `destination` ---
  Impl::DownloadSlot &prev = _impl->downloadSlots[1 - _impl->downloadIndex];
  bool filled = false;
  if (prev.fence) {
    SDL_WaitForGPUFences(_impl->device, true, &prev.fence, 1);
    SDL_ReleaseGPUFence(_impl->device, prev.fence);
    prev.fence = nullptr;
    // Skip a stale slot whose size no longer matches (e.g. after a resize).
    if (prev.buffer && prev.size == size) {
      if (void *mapped =
              SDL_MapGPUTransferBuffer(_impl->device, prev.buffer, false)) {
        std::memcpy(destination, mapped, size);
        SDL_UnmapGPUTransferBuffer(_impl->device, prev.buffer);
        filled = true;
      }
    }
  }

  _impl->downloadIndex = 1 - _impl->downloadIndex;
  return filled;
}

void *PhGpuTexture::nativeTexture() const { return _impl->texture; }

PH_REGISTRATION {
  PhEnum<PhGpuTextureType>("PhGpuTextureType")
      .value("Texture2D", PhGpuTextureType::Texture2D)
      .value("Texture2DArray", PhGpuTextureType::Texture2DArray)
      .value("Texture3D", PhGpuTextureType::Texture3D)
      .value("Cube", PhGpuTextureType::Cube)
      .value("CubeArray", PhGpuTextureType::CubeArray);

  PhEnum<PhGpuTextureFormat>("PhGpuTextureFormat")
      .value("Unknown", PhGpuTextureFormat::Unknown)
      .value("R8", PhGpuTextureFormat::R8)
      .value("RG8", PhGpuTextureFormat::RG8)
      .value("RGBA8", PhGpuTextureFormat::RGBA8)
      .value("BGRA8", PhGpuTextureFormat::BGRA8)
      .value("R16F", PhGpuTextureFormat::R16F)
      .value("RG16F", PhGpuTextureFormat::RG16F)
      .value("RGBA16F", PhGpuTextureFormat::RGBA16F)
      .value("R32F", PhGpuTextureFormat::R32F)
      .value("RG32F", PhGpuTextureFormat::RG32F)
      .value("RGBA32F", PhGpuTextureFormat::RGBA32F)
      .value("D16", PhGpuTextureFormat::D16)
      .value("D24S8", PhGpuTextureFormat::D24S8)
      .value("D32F", PhGpuTextureFormat::D32F)
      .value("D32FS8", PhGpuTextureFormat::D32FS8);

  PhEnum<PhGpuTextureUsage>("PhGpuTextureUsage")
      .value("None", PhGpuTextureUsage::None)
      .value("Sampler", PhGpuTextureUsage::Sampler)
      .value("ColorTarget", PhGpuTextureUsage::ColorTarget)
      .value("DepthStencilTarget", PhGpuTextureUsage::DepthStencilTarget)
      .value("GraphicsStorage", PhGpuTextureUsage::GraphicsStorage)
      .value("ComputeStorageRead", PhGpuTextureUsage::ComputeStorageRead)
      .value("ComputeStorageWrite", PhGpuTextureUsage::ComputeStorageWrite);

  PhType<PhGpuTexture>("PhGpuTexture")
      .constructor<>()
      .method("destroy", &PhGpuTexture::destroy)
      .method("isValid", &PhGpuTexture::isValid)
      .method("type", &PhGpuTexture::type)
      .method("format", &PhGpuTexture::format)
      .method("usage", &PhGpuTexture::usage)
      .method("width", &PhGpuTexture::width)
      .method("height", &PhGpuTexture::height)
      .method("depthOrLayers", &PhGpuTexture::depthOrLayers)
      .method("mipLevels", &PhGpuTexture::mipLevels)
      .method("sampleCount", &PhGpuTexture::sampleCount);
}
