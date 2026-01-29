#include "PhGpuBuffer.hpp"
#include "PhByteArray.hpp"
#include "PhReflection.hpp"
#include <SDL3/SDL_gpu.h>
#include <cstring>
#include <iostream>

struct PhGpuBuffer::Impl {
  SDL_GPUDevice *device = nullptr;
  SDL_GPUBuffer *buffer = nullptr;
  PhGpuBufferDesc desc;
};

PhGpuBuffer::PhGpuBuffer() : _impl(std::make_unique<Impl>()) {}

PhGpuBuffer::~PhGpuBuffer() { destroy(); }

PhGpuBuffer::PhGpuBuffer(PhGpuBuffer &&) noexcept = default;
PhGpuBuffer &PhGpuBuffer::operator=(PhGpuBuffer &&) noexcept = default;

void PhGpuBuffer::destroy() {
  if (_impl->buffer && _impl->device) {
    SDL_ReleaseGPUBuffer(_impl->device, _impl->buffer);
    _impl->buffer = nullptr;
  }
  _impl->device = nullptr;
}

bool PhGpuBuffer::isValid() const { return _impl->buffer != nullptr; }

PhGpuBufferType PhGpuBuffer::type() const { return _impl->desc.type; }

PhGpuBufferUsage PhGpuBuffer::usage() const { return _impl->desc.usage; }

uint32_t PhGpuBuffer::size() const { return _impl->desc.size; }

void PhGpuBuffer::setType(PhGpuBufferType type) { _impl->desc.type = type; }

void PhGpuBuffer::setUsage(PhGpuBufferUsage usage) {
  _impl->desc.usage = usage;
}

void PhGpuBuffer::setSize(uint32_t size) { _impl->desc.size = size; }

bool PhGpuBuffer::create() {
  if (!_impl->device) {
    std::cerr << "Error: PhGpuBuffer has no associated device." << std::endl;
    return false;
  }

  if (_impl->buffer) {
    std::cerr << "Error: Buffer already created." << std::endl;
    return false;
  }

  if (_impl->desc.size == 0) {
    std::cerr << "Error: Buffer size cannot be zero." << std::endl;
    return false;
  }

  SDL_GPUBufferCreateInfo createInfo{};
  // Convert PhGpuBufferType to SDL_GPUBufferUsageFlags
  switch (_impl->desc.type) {
  case PhGpuBufferType::Vertex:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    break;
  case PhGpuBufferType::Index:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    break;
  case PhGpuBufferType::Uniform:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    break;
  case PhGpuBufferType::Storage:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                       SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    break;
  default:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    break;
  }
  createInfo.size = _impl->desc.size;

  _impl->buffer = SDL_CreateGPUBuffer(_impl->device, &createInfo);

  if (!_impl->buffer) {
    std::cerr << "Error: Failed to create buffer: " << SDL_GetError()
              << std::endl;
    return false;
  }

  return true;
}

void PhGpuBuffer::initInternal(void *device, void *buffer,
                                const PhGpuBufferDesc &desc) {
  _impl->device = static_cast<SDL_GPUDevice *>(device);
  _impl->buffer = static_cast<SDL_GPUBuffer *>(buffer);
  _impl->desc = desc;
}

bool PhGpuBuffer::update(const PhByteArray &data, uint32_t offset) {
  if (!_impl->device || !_impl->buffer) {
    std::cerr << "Error: Buffer is not valid." << std::endl;
    return false;
  }

  if (data.empty()) {
    std::cerr << "Error: Data is empty." << std::endl;
    return false;
  }

  if (offset + data.size() > _impl->desc.size) {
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
  bufferDst.buffer = _impl->buffer;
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

void *PhGpuBuffer::nativeBuffer() const { return _impl->buffer; }

PH_REGISTRATION {
  PhType<PhGpuBuffer>("PhGpuBuffer")
      .constructor<>()
      .method("destroy", &PhGpuBuffer::destroy)
      .method("isValid", &PhGpuBuffer::isValid)
      .readonly_property("size", &PhGpuBuffer::size);
}
