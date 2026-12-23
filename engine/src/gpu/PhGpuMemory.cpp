#include "gpu/PhGpuMemory.hpp"

#include <atomic>

namespace {

std::atomic<uint64_t> gTextureBytes{0};
std::atomic<uint64_t> gBufferBytes{0};

} // namespace

uint64_t PhGpuMemory::textureBytes() {
  return gTextureBytes.load(std::memory_order_relaxed);
}

uint64_t PhGpuMemory::bufferBytes() {
  return gBufferBytes.load(std::memory_order_relaxed);
}

void PhGpuMemoryShare::set(uint64_t bytes) {
  // Unsigned, so a smaller share adds what wraps around to less.
  (_of == Of::Textures ? gTextureBytes : gBufferBytes)
      .fetch_add(bytes - _bytes, std::memory_order_relaxed);
  _bytes = bytes;
}
