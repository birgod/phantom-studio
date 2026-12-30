#pragma once

#include "font/PhFontChoice.hpp"
#include "font/PhTextLayout.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// The corners of an arc about `center`, in radians, `detail` pixels to a unit
// of the radius: as many as it needs to look round.
void phAddRound(std::vector<PhVector2f> &out, const PhVector2f &center,
                float radius, float from, float to, float detail = 1.0f);

// Shapes, lines and letters as triangles, for what is painted flat
// (PhPanelPainter, PhDrawing): y down, two numbers to a corner.
class PhPaintMesh {
private:
  std::vector<float> &_vertices;
  std::vector<uint32_t> &_indices;
  float _detail;
  std::vector<float> *_along = nullptr;
  float _at = 0.0f; // what the next corners have there

public:
  // `detail`: how many pixels a unit is, for what has to look round.
  PhPaintMesh(std::vector<float> &vertices, std::vector<uint32_t> &indices,
              float detail = 1.0f)
      : _vertices(vertices), _indices(indices), _detail(detail) {}

  // Has `along` say for each corner from here on where on a line it is: 1.5 is
  // half way from its second point to its third. It must be as long as there
  // are corners.
  void tellAlong(std::vector<float> *along) { _along = along; }

  uint32_t vertex(float x, float y);
  void triangle(uint32_t a, uint32_t b, uint32_t c);
  float detail() const { return _detail; }
  size_t triangles() const { return _indices.size() / 3; }
  // Cuts off what is outside of `rect` of the triangles from `first` on.
  void cut(size_t first, const PhRectf &rect);

  // One all of which is seen from its first point.
  void fan(const std::vector<PhVector2f> &points);
  // Any other: what goes round a place twice, or in and out, is filled too.
  void polygon(const std::vector<PhVector2f> &points);
  void rounded(const PhRectf &rect, float radius);
  // Mitred where it bends, so that a line one can see through is no darker
  // there; where it turns sharply the corner is cut off. One that comes back
  // to its first point has no ends. `widths` has one for each point, or is
  // empty. The ends are round, or `flat`.
  void line(const std::vector<PhVector2f> &points, float width,
            std::span<const float> widths = {}, bool flat = false);
  // One line of it, in the middle of the rect, smaller where it is too long.
  // The font has to be ready, here and below.
  void text(const PhFontChoice &font, const std::string &text,
            const PhRectf &rect, float height, PhTextAlign align);
  // As many lines as it has, the middle of them at `at`.
  void textAt(const PhFontChoice &font, const std::string &text,
              const PhVector2f &at, float height, PhTextAlign align);
};
