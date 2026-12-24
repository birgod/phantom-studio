#pragma once

#include <cstdint>

#include <thorvg.h>
#include <tvgSfntReader.h>

// What a font is to ThorVG, answered by one of ours.
//
// It asks a class derived from one of its own, and it is built without type
// information (but in MSVC's build), so there is none to derive from: that
// class is in a source of its own, built without it too. ⚠️ Nothing that throws
// may be in there. Such a source has the standard's exceptions as types of its
// own, and the linker would take them for everybody's: what is thrown would no
// longer be caught as std::exception anywhere in the engine.
class PhLottieFont {
public:
  virtual ~PhLottieFont() = default;

  virtual bool header(tvg::TextMetrics &line, uint16_t &unitsPerEm) = 0;
  virtual bool positioning(uint32_t left, uint32_t right, tvg::Point &out) = 0;
  virtual bool convert(SfntGlyph &glyph, uint32_t letter, uint16_t unitsPerEm,
                       tvg::RenderPath &path) = 0;
};

// Takes `font` over.
SfntReader *phMakeLottieFontReader(PhLottieFont *font);
