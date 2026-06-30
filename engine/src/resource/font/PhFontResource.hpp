#pragma once

#include "PhApi.hpp"
#include "PhResource.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// How text is rendered. Raster produces a glyph bitmap (glyphBitmap); Polygon
// produces triangle geometry instead (glyphMesh) and yields no bitmap.
enum class PhFontRenderMode { Raster, Polygon };

// All metrics are em-normalized (divided by unitsPerEm) so they are independent
// of pixel size. Baseline is at y = 0, +Y is up.
struct PhFontMetrics {
  float ascent = 0.0f;
  float descent = 0.0f; // negative (below baseline)
  float lineHeight = 0.0f;
  int unitsPerEm = 0;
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

// A rasterized glyph (8-bit coverage) plus its placement relative to the pen.
struct PhGlyphBitmap {
  std::shared_ptr<PhImage> image; // R8 coverage
  int offsetX = 0;                // left offset from pen, pixels
  int offsetY = 0;                // top offset from baseline (+up), pixels
};

// Abstract TrueType/OpenType font resource. Subclasses provide the face file
// (PhFileFontResource: a project file; PhSystemFontResource: an OS-installed
// face resolved via PhFontSystem). Exposes metrics, outlines, triangulated
// meshes and rasterized bitmaps — the shared source from which 2D/3D text
// rendering derives. Per-glyph results are cached on the instance.
//
// Not thread-safe for concurrent glyph queries (assumed single-threaded on the
// render thread); only face creation is globally serialized via PhFontLibrary.
class PH_API PhFontResource : public PhResource {
public:
  PhFontResource();
  ~PhFontResource() override;

  bool needsMainThreadFinalize() const override { return false; }

  bool isFaceReady() const;
  const PhFontMetrics &metrics() const;

  bool hasGlyph(char32_t codepoint) const;
  PhGlyphMetrics glyphMetrics(char32_t codepoint) const;
  float kerning(char32_t left, char32_t right) const; // em-normalized

  const PhGlyphContours &glyphContours(char32_t codepoint) const;
  const PhGlyphMesh &glyphMesh(char32_t codepoint) const;

  PhGlyphBitmap glyphBitmap(char32_t codepoint, int pixelSize) const;

protected:
  void onLoad() override;
  void onUnload() override;

  // Path (engine-virtual or absolute) of the face to load; empty = no face.
  virtual std::string faceFile() const = 0;

  // Drop the current face and re-resolve via faceFile(); for subclasses whose
  // face selection changed (e.g. a system font's family).
  void reloadFace();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
