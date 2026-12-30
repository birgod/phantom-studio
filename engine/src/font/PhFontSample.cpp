#include "font/PhFontSample.hpp"

#include "core/PhImage.hpp"
#include "font/PhTextLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

std::shared_ptr<PhImage> phFontSample(const PhFontChoice &font,
                                      const std::string &text, int pixels,
                                      const PhColor &color) {
  if (!font.isReady() || pixels <= 0)
    return nullptr;
  const PhTextLayout layout = phLayoutText(font, text);
  const auto em = static_cast<float>(pixels);
  const PhFontMetrics &metrics = font.face->metrics();

  // From the beginning of the line on its baseline, y down.
  struct Placed {
    PhGlyphBitmap bitmap;
    int x, y;
  };
  std::vector<Placed> placed;
  int left = 0, right = static_cast<int>(std::ceil(layout.width * em));
  int top = static_cast<int>(std::floor(-metrics.ascent * em));
  int bottom = static_cast<int>(std::ceil(-metrics.descent * em));
  for (const PhPositionedGlyph &glyph : layout.glyphs) {
    const long size = std::lround(em * layout.sizeOf(glyph));
    PhGlyphBitmap bitmap =
        layout.faceOf(glyph, *font.face)
            .glyphBitmap(glyph.glyph, std::max(1, static_cast<int>(size)));
    if (!bitmap.image || !bitmap.image->isValid())
      continue;
    const int x = static_cast<int>(std::lround(glyph.x * em)) + bitmap.offsetX;
    const int y = static_cast<int>(-std::lround(glyph.y * em)) - bitmap.offsetY;
    left = std::min(left, x);
    top = std::min(top, y);
    right = std::max(right, x + bitmap.image->width());
    bottom = std::max(bottom, y + bitmap.image->height());
    placed.push_back({std::move(bitmap), x, y});
  }
  if (placed.empty())
    return nullptr;

  auto sample = std::make_shared<PhImage>(right - left, bottom - top,
                                          PhPixelFormat::RGBA8);
  sample->fill(PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
               PhColor::floatToByte(color.b), 0);
  for (const Placed &one : placed) {
    const uint8_t *cover = one.bitmap.image->data();
    for (int y = 0; y < one.bitmap.image->height(); ++y) {
      uint8_t *to = sample->data() +
                    (static_cast<size_t>(one.y - top + y) * sample->width() +
                     one.x - left) *
                        4;
      // Letters that touch are not lighter there.
      for (int x = 0; x < one.bitmap.image->width(); ++x, to += 4, ++cover)
        to[3] = std::max(to[3], static_cast<uint8_t>(std::lround(
                                    static_cast<float>(*cover) * color.a)));
    }
  }
  return sample;
}
