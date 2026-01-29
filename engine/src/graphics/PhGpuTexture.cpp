#include "PhGpuTexture.hpp"
#include "PhGpuCommandBuffer.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <cstring>
#include <iostream>

struct PhGpuTexture::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUTexture *texture = nullptr;
  PhGpuTextureDesc desc;
};

PhGpuTexture::PhGpuTexture() : _impl(std::make_unique<Impl>()) {}

PhGpuTexture::~PhGpuTexture() { destroy(); }

PhGpuTexture::PhGpuTexture(PhGpuTexture &&) noexcept = default;
PhGpuTexture &PhGpuTexture::operator=(PhGpuTexture &&) noexcept = default;

void PhGpuTexture::destroy() {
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

void PhGpuTexture::initInternal(void *device, void *texture,
                                const PhGpuTextureDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->texture = static_cast<SDL_GPUTexture *>(texture);
  _impl->desc = desc;
}

bool PhGpuTexture::download(PhGpuCommandBuffer &commandBuffer,
                            void *destination) {
  if (!_impl->device || !_impl->texture) {
    std::cerr << "Error: Texture is not valid." << std::endl;
    return false;
  }

  if (!commandBuffer.isValid()) {
    std::cerr << "Error: Command buffer is not valid." << std::endl;
    return false;
  }

  auto *sdlCmdBuffer =
      static_cast<SDL_GPUCommandBuffer *>(commandBuffer.nativeCommandBuffer());

  // Create transfer buffer for download
  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  transferInfo.size =
      _impl->desc.width * _impl->desc.height * 4; // RGBA8 = 4 bytes per pixel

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
  textureRegion.texture = _impl->texture;
  textureRegion.x = 0;
  textureRegion.y = 0;
  textureRegion.z = 0;
  textureRegion.w = _impl->desc.width;
  textureRegion.h = _impl->desc.height;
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
  bool submitResult = SDL_SubmitGPUCommandBuffer(sdlCmdBuffer);
  if (!submitResult) {
    std::cerr << "Error: Failed to submit download command buffer: "
              << SDL_GetError() << std::endl;
    SDL_ReleaseGPUTransferBuffer(_impl->device, transferBuffer);
    return false;
  }

  // Wait for GPU to finish download
  SDL_WaitForGPUIdle(_impl->device);

  // Map transfer buffer to CPU memory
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

  return true;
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
