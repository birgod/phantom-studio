#include "output/PhContactSheet.hpp"

#include "core/PhColor.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhImagePainter.hpp"
#include "font/PhFontFallback.hpp"
#include "font/PhFontSample.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace {
constexpr int kWidest = 400; // one picture
constexpr int kNarrowest = 120;
constexpr int kMost = 8192; // the sheet, either way
constexpr int kGap = 12;
constexpr int kTitle = 16; // letters, in pixels
constexpr int kLine = 13;
constexpr int kLead = 5; // between lines
constexpr PhImagePainter::Colour kPaper{24, 24, 26};
constexpr PhImagePainter::Colour kNothing{48, 48, 52};

// As small as `width`, without the sparkle of points left out on the way.
std::shared_ptr<PhImage> shrunk(const PhImage &picture, int width, int height) {
  auto small = PhImageOps::convert(picture, PhPixelFormat::RGBA8);
  while (small && small->width() >= width * 2 && small->height() >= height * 2)
    small = PhImageOps::resize(*small, small->width() / 2, small->height() / 2);
  return small ? PhImageOps::resize(*small, width, height) : nullptr;
}

void put(const PhImagePainter &onto, const PhImage &picture, int left, int top,
         int width) {
  const int right = std::min(width, picture.width());
  for (int y = 0; y < picture.height(); ++y)
    for (int x = 0; x < right; ++x) {
      const int px = left + x;
      const int py = top + y;
      if (px < 0 || py < 0 || px >= onto.width || py >= onto.height)
        continue;
      const uint8_t *from =
          picture.data() + (static_cast<size_t>(y) * picture.width() + x) * 4;
      uint8_t *to =
          onto.pixels + (static_cast<size_t>(py) * onto.width + px) * 4;
      for (int c = 0; c < 3; ++c)
        to[c] = static_cast<uint8_t>(
            (from[c] * from[3] + to[c] * (255 - from[3])) / 255);
    }
}

int rowsFor(size_t count, int across) {
  return static_cast<int>((count + across - 1) / across);
}
} // namespace

std::shared_ptr<PhImage>
phContactSheet(const std::vector<PhContactPicture> &pictures, int across) {
  if (pictures.empty())
    return nullptr;
  const int count = static_cast<int>(pictures.size());
  float shape = 9.0f / 16.0f; // height to width
  size_t lines = 0;
  for (const auto &picture : pictures)
    lines = std::max(lines, picture.lines.size());
  for (const auto &picture : pictures)
    if (picture.image && picture.image->width() > 0) {
      shape = static_cast<float>(picture.image->height()) /
              static_cast<float>(picture.image->width());
      break;
    }
  // More in a row than can be told apart is no row.
  if (across < 1 || across * (kNarrowest + kGap) + kGap > kMost)
    across =
        std::max(1, static_cast<int>(std::ceil(std::sqrt(
                        static_cast<float>(count) * std::max(shape, 0.1f)))));
  across = std::min(across, count);
  const int rows = rowsFor(pictures.size(), across);
  const int words =
      kTitle + kLead + static_cast<int>(lines) * (kLine + kLead) + kLead;
  const int room = (kMost - kGap) / rows - kGap - words;
  int width = std::min(kWidest, (kMost - kGap) / across - kGap);
  width = std::clamp(
      std::min(width, static_cast<int>(static_cast<float>(room) / shape)), 16,
      kWidest);
  const int height = std::max(1, static_cast<int>(std::lround(shape * width)));

  auto sheet = std::make_shared<PhImage>(across * (width + kGap) + kGap,
                                         rows * (height + words + kGap) + kGap,
                                         PhPixelFormat::RGBA8);
  const PhImagePainter painter{sheet->data(), sheet->width(), sheet->height()};
  painter.rectangle(0, 0, painter.width, painter.height, kPaper);
  const PhFontChoice font{phUsualFace(), nullptr};
  const auto write = [&](const std::string &text, int left, int top, int size,
                         const PhColor &color) {
    if (text.empty() || !font.isReady())
      return;
    if (const auto letters = phFontSample(font, text, size, color))
      put(painter, *letters, left, top, width);
  };
  for (int i = 0; i < count; ++i) {
    const auto &[image, title, captions] = pictures[i];
    const int left = kGap + i % across * (width + kGap);
    int top = kGap + i / across * (height + words + kGap);
    painter.rectangle(left, top, left + width, top + height, kNothing);
    if (image)
      if (const auto small = shrunk(*image, width, height))
        put(painter, *small, left, top, width);
    top += height + kLead;
    write(title, left, top, kTitle, PhColor(0.95f, 0.95f, 0.95f));
    top += kTitle + kLead;
    for (const auto &caption : captions) {
      write(caption, left, top, kLine, PhColor(0.7f, 0.7f, 0.72f));
      top += kLine + kLead;
    }
  }
  return sheet;
}
