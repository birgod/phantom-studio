#pragma once

#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhColorConvertBlit.hpp"
#include "render/PhTexturePool.hpp"

// Reads a canvas of an SDR scene as whatever shows it in 8 bits has it: four
// bytes a pixel, whatever it holds itself (PhSceneColorMode).
inline bool phDownload8Bits(PhGpuCommandBuffer &commands, PhGpuTexture &canvas,
                            void *pixels) {
  if (!phIsFinerThan8Bits(canvas.format()))
    return canvas.download(commands, pixels);
  const auto in8Bits = PhTexturePool::take(canvas.width(), canvas.height(),
                                           PhGpuTextureFormat::RGBA8);
  const auto sampler = PhColorConvertBlit::newSampler();
  return in8Bits && sampler &&
         PhColorConvertBlit::draw(commands, canvas, *sampler, *in8Bits) &&
         in8Bits->download(commands, pixels);
}
