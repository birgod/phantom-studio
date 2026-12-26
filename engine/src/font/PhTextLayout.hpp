#pragma once

#include "font/PhFontFace.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

enum class PhTextAlign { Left, Center, Right };

// A glyph placed by layout, those of a line from left to right as they are
// drawn, whichever way it is read. Positions are em-normalized; multiply by the
// pixel size to get local pixels. The baseline of line 0 is at y = 0; +Y is up,
// so each subsequent line sits at a more negative y.
//
// Glyphs with the same `cluster` are of the same characters, as a letter and
// the marks on it, and stay together. They are next to one another.
struct PhPositionedGlyph {
  PhGlyph glyph{};
  char32_t codepoint = 0; // the first of its characters
  uint32_t cluster = 0;   // which of the text that is, line ends included
  float x = 0.0f;         // where its origin goes
  float y = 0.0f;
  float baseline = 0.0f; // of its line
  float advance = 0.0f;
  int line = 0;
  bool isRightToLeft = false;
};

struct PhTextLayout {
  std::vector<PhPositionedGlyph> glyphs;
  float width = 0.0f;  // em-normalized widest line
  float height = 0.0f; // em-normalized total block height
  float lastBaseline = 0.0f;
  int lineCount = 0;
};

// Decode a UTF-8 string into Unicode code points (invalid bytes skipped).
std::vector<char32_t> PH_API phDecodeUtf8(const std::string &utf8);

// Lay out text as the font wants it: joined letters, ligatures, marks, kerning,
// and each script in the direction it is read. '\n' starts a new line.
// All outputs are em-normalized; lineSpacing scales the font line height, and
// letterSpacing is added between a letter and the next, with which there are no
// ligatures.
PhTextLayout PH_API phLayoutText(const PhFontFace &font,
                                 const std::string &utf8,
                                 PhTextAlign align = PhTextAlign::Left,
                                 float lineSpacing = 1.0f,
                                 float letterSpacing = 0.0f);
