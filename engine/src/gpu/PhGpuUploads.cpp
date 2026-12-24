#include "gpu/PhGpuUploads.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuMeter.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

#include <SDL3/SDL_gpu.h>

namespace {
// Sends in a row that need far less than there is room for, until it is let go
// of: what comes with a scene that is opened is sent once.
constexpr int kKeptFor = 120;
constexpr size_t kLeast = size_t{64} << 10;
} // namespace

struct PhGpuUploads::Impl {
  struct Part {
    SDL_GPUBuffer *buffer;
    uint32_t from, size;
    bool cycle;
  };
  std::weak_ptr<SDL_GPUDevice> device;
  std::vector<uint8_t> data;
  std::vector<Part> parts;
  SDL_GPUTransferBuffer *staging = nullptr;
  size_t room = 0;
  int tooLarge = 0; // sends in a row

  void clear() {
    data.clear();
    parts.clear();
  }
  void dropStaging(SDL_GPUDevice *gpu) {
    if (staging && gpu)
      SDL_ReleaseGPUTransferBuffer(gpu, staging);
    staging = nullptr;
    room = 0;
    tooLarge = 0;
  }
  bool makeRoom(SDL_GPUDevice *gpu) {
    tooLarge = data.size() < room / 4 ? tooLarge + 1 : 0;
    if (staging && data.size() <= room && tooLarge <= kKeptFor)
      return true;
    if (tooLarge > kKeptFor)
      data.shrink_to_fit();
    dropStaging(gpu);
    const size_t size = std::min(
        std::max(data.size() + data.size() / 2, kLeast), size_t{UINT32_MAX});
    SDL_GPUTransferBufferCreateInfo info{};
    info.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    info.size = static_cast<uint32_t>(size);
    staging = SDL_CreateGPUTransferBuffer(gpu, &info);
    room = staging ? size : 0;
    return staging != nullptr;
  }
  bool copy(const std::shared_ptr<SDL_GPUDevice> &gpu) {
    if (!makeRoom(gpu.get()))
      return false;
    // Cycled: the GPU may not have read the last ones yet.
    void *mapped = SDL_MapGPUTransferBuffer(gpu.get(), staging, true);
    if (!mapped)
      return false;
    std::memcpy(mapped, data.data(), data.size());
    SDL_UnmapGPUTransferBuffer(gpu.get(), staging);

    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(gpu.get());
    if (!commands)
      return false;
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(commands);
    if (!pass) {
      SDL_CancelGPUCommandBuffer(commands);
      return false;
    }
    for (const Part &part : parts) {
      const SDL_GPUTransferBufferLocation source{staging, part.from};
      const SDL_GPUBufferRegion target{part.buffer, 0, part.size};
      SDL_UploadToGPUBuffer(pass, &source, &target, part.cycle);
    }
    SDL_EndGPUCopyPass(pass);
    return PhGpuMeter::submit(gpu, commands);
  }
};

PhGpuUploads::PhGpuUploads() : _impl(std::make_unique<Impl>()) {}
PhGpuUploads::~PhGpuUploads() {
  _impl->dropStaging(_impl->device.lock().get());
}

void PhGpuUploads::initInternal(const std::weak_ptr<SDL_GPUDevice> &device) {
  _impl->device = device;
}

bool PhGpuUploads::add(PhGpuBuffer &buffer, std::span<const uint8_t> data) {
  if (!buffer.isValid() || data.empty() || data.size() > buffer.size())
    return false;
  const size_t from = (_impl->data.size() + 15) / 16 * 16;
  if (from + data.size() > UINT32_MAX)
    return false;
  _impl->data.resize(from);
  _impl->data.insert(_impl->data.end(), data.begin(), data.end());
  // A stream buffer as PhGpuBuffer::update() has it.
  _impl->parts.push_back({static_cast<SDL_GPUBuffer *>(buffer.nativeBuffer()),
                          static_cast<uint32_t>(from),
                          static_cast<uint32_t>(data.size()),
                          buffer.usage() == PhGpuBufferUsage::Stream});
  return true;
}

bool PhGpuUploads::send() {
  if (_impl->parts.empty())
    return true;
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  const bool sent = gpu && _impl->copy(gpu);
  _impl->clear();
  return sent;
}
