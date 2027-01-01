#pragma once

#include "font/PhFontChoice.hpp"
#include "font/PhFontFace.hpp"
#include "font/PhRuby.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

// In lines that go down, Left is the top and Right the bottom.
enum class PhTextAlign { Left, Center, Right };

// What PhTextSettings::fallbackSize may be.
inline constexpr float kPhLeastFallbackSize = 0.1f;
inline constexpr float kPhMostFallbackSize = 4.0f;

struct PhTextSettings {
  PhTextAlign align = PhTextAlign::Left;
  float lineSpacing = 1.0f; // scales the font's line height
  // Added between a letter and the next, with which there are no ligatures.
  float letterSpacing = 0.0f;
  // How long a line may be before it goes on in the next, in em; 0 for as long
  // as it is. Where it is broken is as Unicode has it: between words, between
  // most letters of Chinese and Japanese, and within a word that is too long by
  // itself. The spaces there are left out.
  float wrapLength = 0.0f;
  // With them (phPhraseStarts of the text), lines of Japanese are only broken
  // between two phrases, but for one that is too long by itself.
  std::optional<std::span<const uint32_t>> phrases;
  // The lines go down, from right to left. Latin letters lie on their side.
  bool isVertical = false;
  // Numbers of so many digits at most stand upright in those, side by side.
  int uprightDigits = 2;
  // Each digit is as wide as the widest of its kind, in the middle of that: a
  // number takes as much room as any other of as many.
  bool evenDigits = false;
  // A line that goes on in the next is as long as it may be: what is missing
  // goes between its words, and between its Chinese and Japanese letters. The
  // last of a paragraph is aligned as ever.
  bool isJustified = false;
  // Chinese and Japanese brackets, commas and full stops are half as wide as a
  // letter, without the empty half they have: where two of them meet, and at
  // both ends of a line. Those of a font that has them narrow stay as they are.
  bool closesUp = false;
  // A Chinese or Japanese comma or full stop that a line has no room for may
  // stand beyond its end, where it would take a letter along to the next. The
  // text is no wider for it.
  bool hangs = false;
  // Half as large as what they are of (phReadRuby of the text). Lines are then
  // so far apart that there is room for them. Letters that are shorter than
  // theirs are set apart, and none of those are in the next line.
  std::span<const PhRuby> rubies{};
  // The first to be asked for a letter the font has not. What neither has is of
  // one of this computer's that goes with the font (phFaceWith).
  std::shared_ptr<const PhFontFace> fallback;
  // How large all of those are beside the letters of the font, and how far up
  // they are moved, in em; to the right in lines that go down. The lines are as
  // far apart as ever.
  float fallbackSize = 1.0f;
  float fallbackOffset = 0.0f;
  // All three as they are there.
  void setFallback(const PhFontChoice &font) {
    fallback = font.fallback;
    fallbackSize = font.fallbackSize;
    fallbackOffset = font.fallbackOffset;
  }
};

// A glyph placed by layout, those of a line from left to right as they are
// drawn, whichever way it is read. Positions are em-normalized; multiply by the
// pixel size to get local pixels. The baseline of line 0 is at y = 0; +Y is up,
// so each subsequent line sits at a more negative y.
//
// Lines that go down begin at y = 0, those of one from top to bottom, and the
// last of them is at the left, from x = 0 on.
//
// Glyphs with the same `cluster` are of the same characters, as a letter and
// the marks on it, and stay together. They are next to one another.
struct PhPositionedGlyph {
  PhGlyph glyph{};
  char32_t codepoint = 0; // the first of its characters
  uint32_t cluster = 0;   // which of the text that is, line ends included
  float x = 0.0f;         // where its origin goes
  float y = 0.0f;
  float baseline = 0.0f; // of its line; the x of the middle of one going down
  float advance = 0.0f;  // along the line
  float along = 0.0f;    // from where the lines begin, without its own offset
  // What turns the glyph, or makes it narrower, before it goes to x and y: the
  // point (u, v) of it is at (a u + c v, b u + d v).
  std::array<float, 4> shape{1.0f, 0.0f, 0.0f, 1.0f};
  // Where a point of the glyph is.
  PhVector2f placeOf(const PhVector2f &point) const {
    const auto &[a, b, c, d] = shape;
    return {x + a * point.x() + c * point.y(),
            y + b * point.x() + d * point.y()};
  }
  int line = 0;
  // Of which font: 0 for the one the text is set in, and else of that number
  // from 1 on among those that others are taken from (PhTextLayout::faceOf).
  uint16_t font = 0;
  bool isRightToLeft = false;
  // It is of a PhRuby, a letter or a dot, and of the cluster of the letter it
  // is at. It comes after that, and takes no room: its advance is 0, and it is
  // along where that is.
  bool isRuby = false;
};

struct PhTextLayout {
  std::vector<PhPositionedGlyph> glyphs;
  // Those that have the letters which the one it is set in has not:
  // PhTextSettings::fallback, and fonts of this computer.
  std::vector<std::shared_ptr<const PhFontFace>> others;
  // The one a glyph is of; `own` is what the text was laid out in.
  const PhFontFace &faceOf(const PhPositionedGlyph &glyph,
                           const PhFontFace &own) const {
    return glyph.font == 0 ? own : *others[glyph.font - 1];
  }
  // PhTextSettings::fallbackSize of one of those, which is in its shape.
  float othersSize = 1.0f;
  float sizeOf(const PhPositionedGlyph &glyph) const {
    return glyph.font == 0 ? 1.0f : othersSize;
  }
  float width = 0.0f;  // em-normalized widest line, or as wide as it may be
  float height = 0.0f; // em-normalized total block height
  float top = 0.0f;    // the y of its upper side
  bool isVertical = false;
  // The y of the middle of the first line, or the x of one that goes down.
  float firstMiddle = 0.0f;
  float lastBaseline = 0.0f;
  int lineCount = 0;
};

// Decode a UTF-8 string into Unicode code points (invalid bytes skipped).
std::vector<char32_t> PH_API phDecodeUtf8(const std::string &utf8);

// Lay out text as the font wants it: joined letters, ligatures, marks, kerning,
// and each script in the direction it is read. '\n' starts a new line. A letter
// it has not is of another font (PhPositionedGlyph::font), but the lines are as
// high as those of this one.
// All outputs are em-normalized.
PhTextLayout PH_API phLayoutText(const PhFontFace &font,
                                 const std::string &utf8,
                                 const PhTextSettings &settings);
PhTextLayout PH_API phLayoutText(const PhFontFace &font,
                                 const std::string &utf8,
                                 PhTextAlign align = PhTextAlign::Left,
                                 float lineSpacing = 1.0f,
                                 float letterSpacing = 0.0f);
// With what goes with the font. It has to be ready.
PhTextLayout PH_API phLayoutText(const PhFontChoice &font,
                                 const std::string &utf8,
                                 PhTextAlign align = PhTextAlign::Left);
