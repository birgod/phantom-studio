#include "font/PhTextLayout.hpp"

#include "font/PhFontFace.hpp"

#include <algorithm>

std::vector<char32_t> phDecodeUtf8(const std::string &utf8) {
  std::vector<char32_t> out;
  size_t i = 0, n = utf8.size();
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(utf8[i]);
    char32_t cp = 0;
    int extra = 0;
    if (c < 0x80) {
      cp = c;
    } else if ((c >> 5) == 0x6) {
      cp = c & 0x1F;
      extra = 1;
    } else if ((c >> 4) == 0xE) {
      cp = c & 0x0F;
      extra = 2;
    } else if ((c >> 3) == 0x1E) {
      cp = c & 0x07;
      extra = 3;
    } else {
      ++i; // invalid lead byte
      continue;
    }
    if (i + extra >= n)
      break; // truncated sequence
    ++i;
    bool ok = true;
    for (int k = 0; k < extra; ++k, ++i) {
      unsigned char cc = static_cast<unsigned char>(utf8[i]);
      if ((cc >> 6) != 0x2) {
        ok = false;
        break;
      }
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (ok)
      out.push_back(cp);
  }
  return out;
}

PhTextLayout phLayoutText(const PhFontFace &font, const std::string &utf8,
                          PhTextAlign align, float lineSpacing,
                          float letterSpacing) {
  PhTextLayout layout;
  const PhFontMetrics &m = font.metrics();
  if (m.unitsPerEm <= 0)
    return layout;

  std::vector<char32_t> cps = phDecodeUtf8(utf8);
  float lineHeight = m.lineHeight * lineSpacing;

  struct LineGlyph {
    char32_t cp;
    float x;
    float advance;
  };
  std::vector<std::vector<LineGlyph>> lines;
  std::vector<float> widths;

  std::vector<LineGlyph> current;
  float pen = 0.0f;
  char32_t prev = 0;
  auto flushLine = [&]() {
    widths.push_back(pen);
    lines.push_back(std::move(current));
    current.clear();
    pen = 0.0f;
    prev = 0;
  };

  for (char32_t cp : cps) {
    if (cp == U'\n') {
      flushLine();
      continue;
    }
    if (prev != 0)
      pen += font.kerning(prev, cp) + letterSpacing;
    const float advance = font.glyphMetrics(cp).advance;
    current.push_back({cp, pen, advance});
    pen += advance;
    prev = cp;
  }
  flushLine();

  float maxWidth = 0.0f;
  for (float w : widths)
    maxWidth = std::max(maxWidth, w);

  for (size_t i = 0; i < lines.size(); ++i) {
    float baseY = -static_cast<float>(i) * lineHeight;
    float offX = 0.0f;
    if (align == PhTextAlign::Center)
      offX = (maxWidth - widths[i]) * 0.5f;
    else if (align == PhTextAlign::Right)
      offX = maxWidth - widths[i];
    for (const LineGlyph &g : lines[i])
      layout.glyphs.push_back(
          {g.cp, g.x + offX, baseY, g.advance, static_cast<int>(i)});
  }

  layout.width = maxWidth;
  layout.lineCount = static_cast<int>(lines.size());
  layout.height = m.ascent - m.descent +
                  static_cast<float>(layout.lineCount - 1) * lineHeight;
  return layout;
}
