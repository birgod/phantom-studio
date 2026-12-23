#include "device/screen/PhScreenPicture.hpp"

#include "core/PhImage.hpp"
#include "video/PhVideoFramePool.hpp"

#include <algorithm>
#include <bit>
#include <cstring>

namespace {

struct Span {
  int from, size;
};
Span kept(int size, int before, int after) {
  const int from = std::clamp(before, 0, size - 1);
  return {from, std::max(size - from - std::max(after, 0), 1)};
}

// A row at once, in words of a pixel: the compiler makes it several at a time.
void copyRow(const uint8_t *from, uint8_t *to, int pixels, bool swap) {
  static_assert(std::endian::native == std::endian::little);
  const auto each = [&](auto &&change) {
    for (int i = 0; i < pixels; ++i) {
      uint32_t word;
      std::memcpy(&word, from + static_cast<size_t>(i) * 4, 4);
      word = change(word) | 0xFF000000u;
      std::memcpy(to + static_cast<size_t>(i) * 4, &word, 4);
    }
  };
  if (swap)
    each([](uint32_t word) {
      return (word & 0xFFu) << 16 | (word & 0xFF00u) | (word >> 16 & 0xFFu);
    });
  else
    each([](uint32_t word) { return word; });
}

} // namespace

std::shared_ptr<PhImage> phScreenPicture(const PhScreenPixels &pixels,
                                         const PhScreenCrop &crop,
                                         PhVideoFramePool &pool) {
  if (!pixels.data || pixels.width <= 0 || pixels.height <= 0 ||
      pixels.stride < pixels.width * 4)
    return nullptr;
  const Span x = kept(pixels.width, crop.left, crop.right);
  const Span y = kept(pixels.height, crop.top, crop.bottom);
  std::shared_ptr<PhImage> image =
      pool.acquireImage(x.size, y.size, PhPixelFormat::RGBA8);
  if (!image)
    return nullptr;
  const size_t row = static_cast<size_t>(x.size) * 4;
  for (int line = 0; line < y.size; ++line)
    copyRow(pixels.data + static_cast<size_t>(y.from + line) * pixels.stride +
                static_cast<size_t>(x.from) * 4,
            image->data() + static_cast<size_t>(line) * row, x.size,
            pixels.blueFirst);
  return image;
}
