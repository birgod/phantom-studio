#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <webp/encode.h>

// A lossless WebP of RGBA pixels, for tests that read one.
inline std::string webpFile(int width, int height,
                            const std::vector<uint8_t> &pixels) {
  uint8_t *made = nullptr;
  const size_t size =
      WebPEncodeLosslessRGBA(pixels.data(), width, height, width * 4, &made);
  std::string file(reinterpret_cast<const char *>(made), size);
  WebPFree(made);
  return file;
}
