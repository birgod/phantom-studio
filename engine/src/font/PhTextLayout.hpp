#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

class PhFontFace;

enum class PhTextAlign { Left, Center, Right };

// A glyph placed by layout. Positions are em-normalized; multiply by the pixel
// size to get local pixels. Baseline of line 0 is at y = 0; +Y is up, so each
// subsequent line sits at a more negative y.
struct PhPositionedGlyph {
  char32_t codepoint = 0;
  float x = 0.0f; // pen x at the glyph origin
  float y = 0.0f; // baseline y of the glyph's line
  float advance = 0.0f;
  int line = 0;
};

struct PhTextLayout {
  std::vector<PhPositionedGlyph> glyphs;
  float width = 0.0f;  // em-normalized widest line
  float height = 0.0f; // em-normalized total block height
  int lineCount = 0;
};

// Decode a UTF-8 string into Unicode code points (invalid bytes skipped).
std::vector<char32_t> PH_API phDecodeUtf8(const std::string &utf8);

// Lay out text using the font's metrics and kerning. '\n' starts a new line.
// All outputs are em-normalized; lineSpacing scales the font line height, and
// letterSpacing is added between a letter and the next.
PhTextLayout PH_API phLayoutText(const PhFontFace &font,
                                 const std::string &utf8,
                                 PhTextAlign align = PhTextAlign::Left,
                                 float lineSpacing = 1.0f,
                                 float letterSpacing = 0.0f);
