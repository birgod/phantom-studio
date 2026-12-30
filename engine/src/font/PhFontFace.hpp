#pragma once

#include "core/PhVectorPath.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <compare>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhImage;

// Which glyph of a face: its own number of it, not a character's. 0 is the one
// it has for what it does not have.
enum class PhGlyph : uint32_t {};

// All metrics are em-normalized (divided by unitsPerEm) so they are independent
// of pixel size. Baseline is at y = 0, +Y is up.
struct PhFontMetrics {
  float ascent = 0.0f;
  float descent = 0.0f; // negative (below baseline)
  float lineHeight = 0.0f;
  int unitsPerEm = 0;
};

// What another font is to be like to go with one.
struct PhFontLook {
  int weight = 400; // 100 to 900, as CSS has it
  bool hasSerifs = false;
  auto operator<=>(const PhFontLook &) const = default;
};

struct PhGlyphMetrics {
  float advance = 0.0f;
  float bearingX = 0.0f;
  float bearingY = 0.0f; // top bearing, +up
  float width = 0.0f;
  float height = 0.0f;
  bool hasOutline = false;
};

// Glyph outline contours, em-normalized, Y-up, baseline at y = 0. Each contour
// is a closed polyline (Bézier curves flattened).
using PhGlyphContours = std::vector<std::vector<PhVector2f>>;

// Triangulated fill mesh of a glyph (libtess2), em-normalized, Y-up.
struct PhGlyphMesh {
  std::vector<PhVector2f> vertices;
  std::vector<uint32_t> indices;
};

// One glyph of a text as the font wants it written, em-normalized. What it is
// of begins at the character `cluster`; several may be of one, and one of
// several.
struct PhShapedGlyph {
  PhGlyph glyph{};
  uint32_t cluster = 0;
  float advance = 0.0f;
  float x = 0.0f, y = 0.0f; // off the pen
};

// A rasterized glyph (8-bit coverage) plus its placement relative to the pen.
struct PhGlyphBitmap {
  std::shared_ptr<PhImage> image; // R8 coverage
  int offsetX = 0;                // left offset from pen, pixels
  int offsetY = 0;                // top offset from baseline (+up), pixels
};

// One TrueType/OpenType face (FreeType): metrics, outlines, triangulated
// meshes and rasterized bitmaps -- the shared source 2D and 3D text are drawn
// from. Per-glyph results are cached. Glyph queries are serialized on the face;
// face creation is serialized process-wide (PhFontLibrary).
class PH_API PhFontFace {
public:
  // How far above the baseline the top is of the square, one em wide, that a
  // Chinese or Japanese letter fills.
  static constexpr float kSquareTop = 0.88f;

  PhFontFace();
  ~PhFontFace();

  PhFontFace(const PhFontFace &) = delete;
  PhFontFace &operator=(const PhFontFace &) = delete;

  // Opens the face in a file (engine-virtual or absolute); false if it cannot.
  // Of a file with several, the one of that number (PhFontFaceInfo::index).
  bool open(const std::string &file, int index = 0);
  void close();
  bool isReady() const;
  // What it was opened from; empty while it is not ready.
  const std::string &file() const;
  int index() const;
  PhFontLook look() const;
  // A number that a glyph has to itself among those of all faces, also of those
  // opened before: to keep what is made of it by.
  uint64_t keyOf(PhGlyph glyph) const;

  const PhFontMetrics &metrics() const;
  // The glyph a character has by itself, wherever it stands.
  PhGlyph glyphOf(char32_t codepoint) const;
  bool hasGlyph(char32_t codepoint) const {
    return glyphOf(codepoint) != PhGlyph{};
  }
  PhGlyphMetrics glyphMetrics(PhGlyph glyph) const;
  const PhGlyphContours &glyphContours(PhGlyph glyph) const;
  // The same with its curves as they are, made anew each time.
  PhVectorPath glyphPath(PhGlyph glyph) const;
  const PhGlyphMesh &glyphMesh(PhGlyph glyph) const;
  PhGlyphBitmap glyphBitmap(PhGlyph glyph, int pixelSize) const;
  // Of a character by itself.
  PhGlyphMetrics glyphMetrics(char32_t codepoint) const {
    return glyphMetrics(glyphOf(codepoint));
  }
  const PhGlyphContours &glyphContours(char32_t codepoint) const {
    return glyphContours(glyphOf(codepoint));
  }
  const PhGlyphMesh &glyphMesh(char32_t codepoint) const {
    return glyphMesh(glyphOf(codepoint));
  }
  PhGlyphBitmap glyphBitmap(char32_t codepoint, int pixelSize) const {
    return glyphBitmap(glyphOf(codepoint), pixelSize);
  }
  float kerning(char32_t left, char32_t right) const; // em-normalized

  // `count` characters of a text from `from` on, all in one script (a tag of
  // ISO 15924) and one direction, as they are drawn from left to right. Those
  // around them count where letters join. `ligatures` may draw several as one.
  std::vector<PhShapedGlyph> shape(std::span<const char32_t> text, size_t from,
                                   size_t count, uint32_t script,
                                   bool isRightToLeft, bool ligatures) const;
  // The same for a line that goes down, of characters that stand upright in it:
  // `advance` is downwards, and `x` and `y` are off a pen in the middle of the
  // line. Brackets and such are as the font has them for that, if it has.
  std::vector<PhShapedGlyph> shapeDown(std::span<const char32_t> text,
                                       size_t from, size_t count,
                                       uint32_t script, bool ligatures) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
