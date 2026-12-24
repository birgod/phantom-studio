#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>

/**
 * @brief Textures to draw on for a moment, shared by the whole process
 *
 * What is taken is nobody else's until it is let go of, which is as soon as the
 * commands that read it are written: the next to take it draws on it later in
 * the same commands, or in ones after them. One that nobody has taken for a few
 * seconds is freed.
 *
 * Any thread.
 */
class PH_API PhTexturePool {
public:
  // Given back when the last of it is gone. Its content is whatever was drawn
  // on it last; it is built to be cleared to nothing (0, 0, 0, 0).
  using Taken = std::shared_ptr<PhGpuTexture>;

  // One to sample too, unless it has several samples. Null without a GPU, or
  // when there is no memory for it.
  static Taken take(uint32_t width, uint32_t height, PhGpuTextureFormat format,
                    PhGpuSampleCount samples = PhGpuSampleCount::Count1);

  // Frees what has not been used for a while. take() does so too.
  static void dropUnused();

  // What all of them take up, those taken too.
  static uint64_t bytes();
};
