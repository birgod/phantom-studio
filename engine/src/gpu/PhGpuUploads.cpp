#include "gpu/PhGpuUploads.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuMeter.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <vector>

#include <SDL3/SDL_gpu.h>

namespace {
using Clock = std::chrono::steady_clock;
// How long all that is sent may need far less than there is room for, until
// that is let go of: what comes with a scene that is opened is sent once. ⚠️ Not
// so many sends: there may be a hundred of them in a frame, each with a copy of
// the room, and all of those would be made anew.
constexpr auto kKeptFor = std::chrono::seconds(2);
constexpr size_t kLeast = size_t{64} << 10;
} // namespace

struct PhGpuUploads::Impl {
  struct Part {
    SDL_GPUBuffer *buffer;
    uint32_t from, to, size;
    bool cycle;
  };
  std::weak_ptr<SDL_GPUDevice> device;
  std::vector<uint8_t> data;
  std::vector<Part> parts;
  SDL_GPUTransferBuffer *staging = nullptr;
  size_t room = 0;
  Clock::time_point lastFull; // when most of the room was needed

  void clear() {
    data.clear();
    parts.clear();
  }
  void dropStaging(SDL_GPUDevice *gpu) {
    if (staging && gpu)
      SDL_ReleaseGPUTransferBuffer(gpu, staging);
    staging = nullptr;
    room = 0;
  }
  bool makeRoom(SDL_GPUDevice *gpu) {
    const auto now = Clock::now();
    if (room <= kLeast || data.size() >= room / 4)
      lastFull = now;
    const bool isTooLarge = now - lastFull > kKeptFor;
    if (staging && data.size() <= room && !isTooLarge)
      return true;
    if (isTooLarge)
      data.shrink_to_fit();
    lastFull = now;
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
  bool stage(SDL_GPUDevice *gpu) {
    if (!makeRoom(gpu))
      return false;
    // Cycled: the GPU may not have read the last ones yet.
    void *mapped = SDL_MapGPUTransferBuffer(gpu, staging, true);
    if (!mapped)
      return false;
    std::memcpy(mapped, data.data(), data.size());
    SDL_UnmapGPUTransferBuffer(gpu, staging);
    return true;
  }
  bool copy(SDL_GPUCommandBuffer *commands) const {
    SDL_GPUCopyPass *pass = SDL_BeginGPUCopyPass(commands);
    if (!pass)
      return false;
    for (const Part &part : parts) {
      const SDL_GPUTransferBufferLocation source{staging, part.from};
      const SDL_GPUBufferRegion target{part.buffer, part.to, part.size};
      SDL_UploadToGPUBuffer(pass, &source, &target, part.cycle);
    }
    SDL_EndGPUCopyPass(pass);
    return true;
  }
  bool submit(const std::shared_ptr<SDL_GPUDevice> &gpu) {
    if (!stage(gpu.get()))
      return false;
    SDL_GPUCommandBuffer *commands = SDL_AcquireGPUCommandBuffer(gpu.get());
    if (!commands)
      return false;
    if (copy(commands))
      return PhGpuMeter::submit(gpu, commands);
    SDL_CancelGPUCommandBuffer(commands);
    return false;
  }
};

PhGpuUploads::PhGpuUploads() : _impl(std::make_unique<Impl>()) {}
PhGpuUploads::~PhGpuUploads() {
  _impl->dropStaging(_impl->device.lock().get());
}

void PhGpuUploads::initInternal(const std::weak_ptr<SDL_GPUDevice> &device) {
  _impl->device = device;
}

bool PhGpuUploads::add(PhGpuBuffer &buffer, std::span<const uint8_t> data,
                       uint32_t offset) {
  if (!buffer.isValid() || data.empty() || offset > buffer.size() ||
      data.size() > buffer.size() - offset)
    return false;
  const size_t from = (_impl->data.size() + 15) / 16 * 16;
  if (from + data.size() > UINT32_MAX)
    return false;
  _impl->data.resize(from);
  _impl->data.insert(_impl->data.end(), data.begin(), data.end());
  // A stream buffer as PhGpuBuffer::update() has it.
  _impl->parts.push_back({static_cast<SDL_GPUBuffer *>(buffer.nativeBuffer()),
                          static_cast<uint32_t>(from), offset,
                          static_cast<uint32_t>(data.size()),
                          buffer.usage() == PhGpuBufferUsage::Stream});
  return true;
}

bool PhGpuUploads::send() {
  if (_impl->parts.empty())
    return true;
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  const bool sent = gpu && _impl->submit(gpu);
  _impl->clear();
  return sent;
}
bool PhGpuUploads::send(PhGpuCommandBuffer &commands) {
  if (_impl->parts.empty())
    return true;
  const std::shared_ptr<SDL_GPUDevice> gpu = _impl->device.lock();
  auto *native =
      static_cast<SDL_GPUCommandBuffer *>(commands.nativeCommandBuffer());
  const bool sent =
      gpu && native && _impl->stage(gpu.get()) && _impl->copy(native);
  _impl->clear();
  return sent;
}
