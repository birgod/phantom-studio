#include "PhStreamDeckDrawing.hpp"

#include <core/PhImageOps.hpp>
#include <font/PhFontFace.hpp>
#include <font/PhTextLayout.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {

using Pixel = std::array<uint8_t, 3>;
using Line = std::vector<char32_t>;

Pixel pixelOf(const PhColor &color) {
  return {PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
          PhColor::floatToByte(color.b)};
}

void mix(PhImage &canvas, int x, int y, const uint8_t *color, int cover) {
  if (x < 0 || y < 0 || x >= canvas.width() || y >= canvas.height())
    return;
  uint8_t *to =
      canvas.data() + (static_cast<size_t>(y) * canvas.width() + x) * 3;
  for (int i = 0; i < 3; ++i)
    to[i] = static_cast<uint8_t>(
        (to[i] * (255 - cover) + color[i] * cover + 127) / 255);
}

int frameOf(const PhImage &canvas) { return std::max(3, canvas.height() / 16); }

// Its middle, as large as it takes to leave nothing uncovered.
void drawPicture(PhImage &canvas, const PhImage &source) {
  auto picture = PhImageOps::convert(source, PhPixelFormat::RGBA8);
  if (!picture || !picture->isValid())
    return;
  const double scale =
      std::max(static_cast<double>(canvas.width()) / picture->width(),
               static_cast<double>(canvas.height()) / picture->height());
  const int width = std::max(
      canvas.width(), static_cast<int>(std::lround(picture->width() * scale)));
  const int height =
      std::max(canvas.height(),
               static_cast<int>(std::lround(picture->height() * scale)));
  // By halves first: one step from a photo to a key would skip most of it.
  while (picture->width() > width * 2 && picture->height() > height * 2) {
    picture = PhImageOps::resize(*picture, picture->width() / 2,
                                 picture->height() / 2);
    if (!picture)
      return;
  }
  picture = PhImageOps::resize(*picture, width, height);
  if (!picture)
    return;
  const int left = (width - canvas.width()) / 2;
  const int top = (height - canvas.height()) / 2;
  for (int y = 0; y < canvas.height(); ++y)
    for (int x = 0; x < canvas.width(); ++x) {
      const uint8_t *from =
          picture->data() +
          (static_cast<size_t>(y + top) * width + x + left) * 4;
      mix(canvas, x, y, from, from[3]);
    }
}

// Japanese and its neighbours are written without spaces.
bool breaksAnywhere(char32_t c) { return c >= 0x2E80 && c < 0x1F000; }

float widthOf(const PhFontFace &face, const Line &line) {
  float width = 0.0f;
  for (size_t i = 0; i < line.size(); ++i) {
    width += face.glyphMetrics(line[i]).advance;
    if (i + 1 < line.size())
      width += face.kerning(line[i], line[i + 1]);
  }
  return width;
}

// `text` in lines no wider than `most` ems. False when a word is.
bool wrap(const PhFontFace &face, const std::vector<char32_t> &text, float most,
          std::vector<Line> &lines) {
  lines.assign(1, {});
  Line word;
  bool fits = true;
  const auto endWord = [&] {
    if (word.empty())
      return;
    Line longer = lines.back();
    longer.insert(longer.end(), word.begin(), word.end());
    if (!lines.back().empty() && widthOf(face, longer) > most) {
      while (word.front() == U' ' && word.size() > 1)
        word.erase(word.begin());
      lines.push_back(word);
    } else
      lines.back() = std::move(longer);
    fits = fits && widthOf(face, lines.back()) <= most;
    word.clear();
  };
  for (const char32_t c : text) {
    if (c == U'\n') {
      endWord();
      lines.emplace_back();
      continue;
    }
    if (c < U' ')
      continue;
    if (c == U' ' || breaksAnywhere(c))
      endWord();
    word.push_back(c);
    if (breaksAnywhere(c))
      endWord();
  }
  endWord();
  return fits;
}

void drawText(PhImage &canvas, const PhStreamDeckLook &look,
              const PhFontFace &face) {
  const std::vector<char32_t> text = phDecodeUtf8(look.text);
  const float lineHeight = std::max(face.metrics().lineHeight, 0.1f);
  // Clear of a frame, so that the text stays where it is as one comes.
  const int margin = frameOf(canvas) + 2;
  const float width = static_cast<float>(canvas.width() - 2 * margin);
  const float height = static_cast<float>(canvas.height() - 2 * margin);
  const bool caption = look.image != nullptr;

  // As large as it fits.
  const int least = std::max(9, canvas.height() / 9);
  int size = std::max(least, canvas.height() * (caption ? 2 : 4) / 10);
  std::vector<Line> lines;
  for (;; --size) {
    const bool fits = wrap(face, text, width / size, lines);
    if (size <= least || (fits && lineHeight * size * lines.size() <= height))
      break;
  }

  const float block = lineHeight * size * lines.size();
  const float top =
      margin + (caption ? height - block : (height - block) / 2.0f);
  const float ascent =
      (lineHeight + face.metrics().ascent + face.metrics().descent) / 2.0f;
  const Pixel color = pixelOf(look.textColor);
  // Read on any picture: behind it, what its colour is not.
  const bool light = look.textColor.r * 0.3f + look.textColor.g * 0.6f +
                         look.textColor.b * 0.1f >
                     0.5f;
  const Pixel behind = light ? Pixel{0, 0, 0} : Pixel{255, 255, 255};

  const auto draw = [&](int dx, int dy, const Pixel &with) {
    for (size_t i = 0; i < lines.size(); ++i) {
      const Line &line = lines[i];
      float x = margin + (width - widthOf(face, line) * size) / 2.0f;
      const float baseline = top + (lineHeight * i + ascent) * size;
      for (size_t c = 0; c < line.size(); ++c) {
        const PhGlyphBitmap glyph = face.glyphBitmap(line[c], size);
        if (glyph.image && glyph.image->isValid()) {
          const int left =
              static_cast<int>(std::lround(x)) + glyph.offsetX + dx;
          const int above =
              static_cast<int>(std::lround(baseline)) - glyph.offsetY + dy;
          const uint8_t *cover = glyph.image->data();
          for (int gy = 0; gy < glyph.image->height(); ++gy)
            for (int gx = 0; gx < glyph.image->width(); ++gx)
              mix(canvas, left + gx, above + gy, with.data(), *cover++);
        }
        x += face.glyphMetrics(line[c]).advance * size;
        if (c + 1 < line.size())
          x += face.kerning(line[c], line[c + 1]) * size;
      }
    }
  };
  if (caption)
    for (const auto &[dx, dy] :
         {std::pair{-1, 0}, {1, 0}, {0, -1}, {0, 1}, {1, 1}})
      draw(dx, dy, behind);
  draw(0, 0, color);
}

void drawFrame(PhImage &canvas, const PhColor &color) {
  const Pixel pixel = pixelOf(color);
  const int thick = frameOf(canvas);
  for (int y = 0; y < canvas.height(); ++y)
    for (int x = 0; x < canvas.width(); ++x)
      if (x < thick || y < thick || x >= canvas.width() - thick ||
          y >= canvas.height() - thick)
        mix(canvas, x, y, pixel.data(), 255);
}

} // namespace

PhImage phDrawStreamDeckLook(const PhStreamDeckLook &look, int width,
                             int height, const PhFontFace *face) {
  PhImage canvas(width, height, PhPixelFormat::RGB8);
  const Pixel ground = pixelOf(look.color);
  uint8_t *to = canvas.data();
  for (int i = 0; i < width * height; ++i, to += 3)
    std::copy(ground.begin(), ground.end(), to);
  if (look.image && look.image->isValid())
    drawPicture(canvas, *look.image);
  if (!look.text.empty() && face && face->isReady())
    drawText(canvas, look, *face);
  if (look.framed)
    drawFrame(canvas, look.textColor);
  return canvas;
}

void phPlaceStreamDeckPicture(PhImage &canvas, const PhImage &picture, int x) {
  const int width = std::min(picture.width(), canvas.width() - x);
  if (x < 0 || width <= 0)
    return;
  for (int y = 0; y < std::min(picture.height(), canvas.height()); ++y)
    std::copy_n(picture.data() + static_cast<size_t>(y) * picture.width() * 3,
                static_cast<size_t>(width) * 3,
                canvas.data() +
                    (static_cast<size_t>(y) * canvas.width() + x) * 3);
}
