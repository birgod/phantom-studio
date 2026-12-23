#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>

// How much video memory the engine has asked for: its textures and buffers, by
// their size. SDL does not say what the device holds, so this is the least it
// can be: a target drawn into anew while the GPU still reads what it held
// (PhGpuColorTargetInfo::cycle) has several backings, counted once here, and
// what Qt and the driver take is not in it at all.
class PH_API PhGpuMemory {
public:
  static uint64_t textureBytes();
  static uint64_t bufferBytes();
};

// The part of it one texture or buffer has, let go of with it.
class PhGpuMemoryShare {
public:
  enum class Of { Textures, Buffers };

  explicit PhGpuMemoryShare(Of of) : _of(of) {}
  ~PhGpuMemoryShare() { set(0); }
  PhGpuMemoryShare(const PhGpuMemoryShare &) = delete;
  PhGpuMemoryShare &operator=(const PhGpuMemoryShare &) = delete;

  void set(uint64_t bytes);

private:
  Of _of;
  uint64_t _bytes = 0;
};
