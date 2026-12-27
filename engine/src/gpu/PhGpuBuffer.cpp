#include "gpu/PhGpuBuffer.hpp"

#include "core/PhByteArray.hpp"
#include "gpu/PhGpuMemory.hpp"
#include "gpu/PhGpuMeter.hpp"
#include "reflection/PhReflection.hpp"

#include <cstring>

#include <SDL3/SDL_gpu.h>

struct PhGpuBuffer::Impl {
  std::weak_ptr<SDL_GPUDevice> device;
  SDL_GPUBuffer *buffer = nullptr;
  PhGpuBufferDesc desc;
  PhGpuMemoryShare memory{PhGpuMemoryShare::Of::Buffers};

  // Upload staging kept for a buffer that is rewritten again and again (a
  // stream buffer, or anything updated twice), sized to the whole buffer.
  // Creating one per update is what Direct3D 12 makes expensive -- each is its
  // own committed resource -- and the 2D transform gizmo rewrites several
  // buffers every frame: with a node selected that alone was 6-10ms of every
  // editor-view render, inside the render lock.
  SDL_GPUTransferBuffer *uploadBuffer = nullptr;
  bool updatedBefore = false;

  // See startRead().
  SDL_GPUTransferBuffer *readBuffer = nullptr;
  uint32_t readRoom = 0;
  uint32_t readBytes = 0;
  SDL_GPUFence *readFence = nullptr;

  // ⚠️ Through a wait, though it may have signalled: see releaseSignaledFence
  // in PhGpuTexture.cpp.
  void endRead(SDL_GPUDevice *gpu) {
    SDL_WaitForGPUFences(gpu, true, &readFence, 1);
    SDL_ReleaseGPUFence(gpu, readFence);
    readFence = nullptr;
  }
};

PhGpuBuffer::PhGpuBuffer() : _impl(std::make_unique<Impl>()) {}

PhGpuBuffer::~PhGpuBuffer() { destroy(); }

PhGpuBuffer::PhGpuBuffer(PhGpuBuffer &&) noexcept = default;
PhGpuBuffer &PhGpuBuffer::operator=(PhGpuBuffer &&) noexcept = default;

void PhGpuBuffer::destroy() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (_impl->uploadBuffer && gpu) {
    SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->uploadBuffer);
    _impl->uploadBuffer = nullptr;
  }
  _impl->updatedBefore = false;
  if (_impl->readFence && gpu)
    _impl->endRead(gpu.get());
  _impl->readFence = nullptr;
  if (_impl->readBuffer && gpu)
    SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->readBuffer);
  _impl->readBuffer = nullptr;
  if (_impl->buffer && gpu) {
    SDL_ReleaseGPUBuffer(gpu.get(), _impl->buffer);
    _impl->buffer = nullptr;
  }
  _impl->memory.set(0);
  _impl->device.reset();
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
void PhGpuBuffer::setComputeWritable(bool writable) {
  _impl->desc.computeWritable = writable;
}

void PhGpuBuffer::setComputeReadable(bool readable) {
  _impl->desc.computeReadable = readable;
}

bool PhGpuBuffer::create() {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu)
    return false;

  if (_impl->buffer)
    return false;

  if (_impl->desc.size == 0)
    return false;

  SDL_GPUBufferCreateInfo createInfo{};
  switch (_impl->desc.type) {
  case PhGpuBufferType::Vertex:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    if (_impl->desc.computeWritable)
      createInfo.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    if (_impl->desc.computeReadable)
      createInfo.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ;
    break;
  case PhGpuBufferType::Index:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_INDEX;
    if (_impl->desc.computeWritable)
      createInfo.usage |= SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    break;
  case PhGpuBufferType::Uniform:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    break;
  case PhGpuBufferType::Storage:
    // Read by compute and by draws (a vertex stage's storage buffers).
    createInfo.usage = SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                       SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE |
                       SDL_GPU_BUFFERUSAGE_GRAPHICS_STORAGE_READ;
    break;
  case PhGpuBufferType::Arguments:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_INDIRECT |
                       SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_READ |
                       SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE;
    break;
  default:
    createInfo.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    break;
  }
  createInfo.size = _impl->desc.size;

  _impl->buffer = SDL_CreateGPUBuffer(gpu.get(), &createInfo);

  if (!_impl->buffer)
    return false;

  _impl->memory.set(createInfo.size);
  return true;
}

void PhGpuBuffer::initInternal(const std::weak_ptr<SDL_GPUDevice> &device,
                               void *buffer, const PhGpuBufferDesc &desc) {
  _impl->device = device;
  _impl->buffer = static_cast<SDL_GPUBuffer *>(buffer);
  _impl->desc = desc;
}

bool PhGpuBuffer::update(const PhByteArray &data, uint32_t offset) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->buffer)
    return false;

  if (data.empty())
    return false;

  if (offset + data.size() > _impl->desc.size)
    return false;

  // A stream buffer is rewritten every frame from its first update; anything
  // else keeps staging once it has been updated a second time (see
  // Impl::uploadBuffer). A one-off upload never holds memory it won't reuse.
  const bool keep =
      _impl->desc.usage == PhGpuBufferUsage::Stream || _impl->updatedBefore;
  SDL_GPUTransferBuffer *transferBuffer = nullptr;
  if (keep) {
    if (!_impl->uploadBuffer) {
      SDL_GPUTransferBufferCreateInfo transferInfo{};
      transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
      transferInfo.size = _impl->desc.size;
      _impl->uploadBuffer =
          SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
    }
    transferBuffer = _impl->uploadBuffer;
  } else {
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    transferInfo.size = static_cast<uint32_t>(data.size());
    transferBuffer = SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
  }

  if (!transferBuffer)
    return false;
  // Releases a one-off buffer; the kept one lives until destroy().
  auto releaseTransient = [&] {
    if (!keep)
      SDL_ReleaseGPUTransferBuffer(gpu.get(), transferBuffer);
  };

  // Cycled when kept: the previous update's copy may not have run yet, and
  // cycling hands this write a free backing instead of overwriting that one.
  void *mappedData = SDL_MapGPUTransferBuffer(gpu.get(), transferBuffer, keep);
  if (!mappedData) {
    releaseTransient();
    return false;
  }

  std::memcpy(mappedData, data.data(), data.size());
  SDL_UnmapGPUTransferBuffer(gpu.get(), transferBuffer);

  SDL_GPUCommandBuffer *cmdBuffer = SDL_AcquireGPUCommandBuffer(gpu.get());
  if (!cmdBuffer) {
    releaseTransient();
    return false;
  }

  SDL_GPUCopyPass *copyPass = SDL_BeginGPUCopyPass(cmdBuffer);
  if (!copyPass) {
    SDL_CancelGPUCommandBuffer(cmdBuffer);
    releaseTransient();
    return false;
  }

  SDL_GPUTransferBufferLocation transferSrc{};
  transferSrc.transfer_buffer = transferBuffer;
  transferSrc.offset = 0;

  SDL_GPUBufferRegion bufferDst{};
  bufferDst.buffer = _impl->buffer;
  bufferDst.offset = offset;
  bufferDst.size = data.size();

  // A stream buffer is rewritten whole every frame, usually while draws from
  // its last contents are still queued -- or recorded into a command buffer
  // that has not been submitted yet, which this copy (submitted now) would
  // otherwise overtake. Cycling gives the new contents their own backing and
  // leaves those draws theirs. Only a whole rewrite may cycle: a fresh backing
  // does not carry over the bytes a partial update leaves alone.
  const bool cycle =
      _impl->desc.usage == PhGpuBufferUsage::Stream && offset == 0;
  SDL_UploadToGPUBuffer(copyPass, &transferSrc, &bufferDst, cycle);

  SDL_EndGPUCopyPass(copyPass);

  // Not waiting for idle: the data is already in the transfer buffer, whose
  // release SDL defers until the copy has run, and anything drawing from this
  // buffer is submitted after it on the same queue. Waiting made every update
  // wait for the whole GPU -- on Direct3D 12 including queued presents -- and
  // the 2D transform gizmo updates several buffers every frame, inside the
  // render lock: selecting a node visibly dragged the scene below its rate.
  bool submitResult = PhGpuMeter::submit(gpu, cmdBuffer);
  releaseTransient();
  _impl->updatedBefore = true;
  return submitResult;
}

bool PhGpuBuffer::read(std::vector<uint8_t> &out) const {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->buffer)
    return false;
  SDL_GPUTransferBufferCreateInfo transferInfo{};
  transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
  transferInfo.size = _impl->desc.size;
  SDL_GPUTransferBuffer *transfer =
      SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
  if (!transfer)
    return false;
  bool copied = false;
  if (SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(gpu.get())) {
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(commands);
    SDL_GPUBufferRegion region{};
    region.buffer = _impl->buffer;
    region.size = _impl->desc.size;
    SDL_GPUTransferBufferLocation target{};
    target.transfer_buffer = transfer;
    SDL_DownloadFromGPUBuffer(pass, &region, &target);
    SDL_EndGPUCopyPass(pass);
    if (SDL_GPUFence *fence = PhGpuMeter::submitWithFence(gpu, commands)) {
      copied = SDL_WaitForGPUFences(gpu.get(), true, &fence, 1);
      SDL_ReleaseGPUFence(gpu.get(), fence);
    }
  }
  if (copied) {
    if (const void *mapped =
            SDL_MapGPUTransferBuffer(gpu.get(), transfer, false)) {
      const auto *bytes = static_cast<const uint8_t *>(mapped);
      out.assign(bytes, bytes + _impl->desc.size);
      SDL_UnmapGPUTransferBuffer(gpu.get(), transfer);
    } else {
      copied = false;
    }
  }
  SDL_ReleaseGPUTransferBuffer(gpu.get(), transfer);
  return copied;
}

bool PhGpuBuffer::startRead(uint32_t bytes) {
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu || !_impl->buffer || _impl->readFence || bytes == 0 ||
      bytes > _impl->desc.size)
    return false;
  if (_impl->readBuffer && _impl->readRoom < bytes) {
    SDL_ReleaseGPUTransferBuffer(gpu.get(), _impl->readBuffer);
    _impl->readBuffer = nullptr;
  }
  if (!_impl->readBuffer) {
    SDL_GPUTransferBufferCreateInfo transferInfo{};
    transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
    transferInfo.size = bytes;
    _impl->readBuffer = SDL_CreateGPUTransferBuffer(gpu.get(), &transferInfo);
    _impl->readRoom = bytes;
  }
  SDL_GPUCommandBuffer *commands =
      _impl->readBuffer ? SDL_AcquireGPUCommandBuffer(gpu.get()) : nullptr;
  if (!commands)
    return false;
  SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(commands);
  SDL_GPUBufferRegion region{};
  region.buffer = _impl->buffer;
  region.size = bytes;
  SDL_GPUTransferBufferLocation target{};
  target.transfer_buffer = _impl->readBuffer;
  SDL_DownloadFromGPUBuffer(pass, &region, &target);
  SDL_EndGPUCopyPass(pass);
  _impl->readFence = PhGpuMeter::submitWithFence(gpu, commands);
  _impl->readBytes = bytes;
  return _impl->readFence != nullptr;
}

bool PhGpuBuffer::takeRead(std::vector<uint8_t> &out) {
  if (!_impl->readFence)
    return false;
  out.clear();
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  if (!gpu) {
    _impl->readFence = nullptr;
    return true;
  }
  if (!SDL_QueryGPUFence(gpu.get(), _impl->readFence))
    return false;
  _impl->endRead(gpu.get());
  if (const void *mapped =
          SDL_MapGPUTransferBuffer(gpu.get(), _impl->readBuffer, false)) {
    const auto *bytes = static_cast<const uint8_t *>(mapped);
    out.assign(bytes, bytes + _impl->readBytes);
    SDL_UnmapGPUTransferBuffer(gpu.get(), _impl->readBuffer);
  }
  return true;
}

void *PhGpuBuffer::nativeBuffer() const { return _impl->buffer; }

PH_REGISTRATION {
  PhType<PhGpuBuffer>("GpuBuffer")
      .module("Gpu")
      .constructor<>()
      .method("destroy", &PhGpuBuffer::destroy)
      .method("isValid", &PhGpuBuffer::isValid)
      .readOnlyProperty("size", &PhGpuBuffer::size);
}
