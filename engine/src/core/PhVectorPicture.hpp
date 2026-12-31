#pragma once

#include "core/PhColor.hpp"
#include "core/PhMeshExtrude.hpp"
#include "core/PhOutlines.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

// What a shape of a picture is filled with: one colour, or a gradient.
struct PH_API PhVectorPaint {
  enum class Kind : uint8_t { Solid, Linear, Radial, Angular };
  // What a gradient does past its ends.
  enum class Spread : uint8_t { Pad, Reflect, Repeat };
  struct Stop {
    float at = 0.0f;
    PhColor color;
  };

  Kind kind = Kind::Solid;
  Spread spread = Spread::Pad;
  PhColor color{0.0f, 0.0f, 0.0f, 1.0f};
  std::vector<Stop> stops; // in their order, at least one of a gradient
  // From a place in the picture to one in the gradient: X' = m0 X + m2 Y + m4
  // and Y' = m1 X + m3 Y + m5. A linear one goes along X' from 0 to 1, a radial
  // one from the origin outwards to 1, an angular one once around the origin,
  // from X' on towards Y'.
  std::array<float, 6> toGradient{1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f};
  // Radial: the circle the colours start from, where it is not the origin. In
  // the gradient's places.
  PhVector2f focal{0.0f, 0.0f};
  float focalRadius = 0.0f;
  // How far its colours are moved on from where it begins, in its length, or
  // around an angular one. PhVectorPicture::solid() and PhPictureShape2d know
  // nothing of it: no file has any.
  float offset = 0.0f;

  bool isOffCentre() const {
    return kind == Kind::Radial &&
           (focal != PhVector2f(0.0f, 0.0f) || focalRadius > 0.0f);
  }
  // That circle as it is drawn: one that is not inside is held to the edge, or
  // there would be no colours on one side.
  PhVector2f focalWithin() const;
  float focalRadiusWithin() const;
  PhVector2f gradientAt(const PhVector2f &place) const;
  // How far along the gradient a place in it is, which may be past its ends.
  float alongAt(const PhVector2f &inGradient) const;
  // Of a gradient, `along` of its way, as it is within its ends.
  PhColor colorAlong(float along) const;
  // The offset by whole turns less, which make no difference.
  float offsetWithin() const;
  PhColor colorAt(const PhVector2f &place) const;
  bool isOpaque() const;
  // Of its colours, the one that hides most.
  float mostOpacity() const;
};

// A drawing of shapes, sharp at any size: an SVG as it is read (PhSvg). In its
// own units from the top-left, X to the right and Y down.
class PH_API PhVectorPicture {
public:
  struct Shape {
    // As PhOutlines::enclosed gives them, but seen upside down.
    std::vector<PhOutlines::Outline> outlines;
    PhVectorPaint paint;
    // Of one drawn with a pen, the ways it went, as far as they are in the
    // picture: for what draws lines and no surfaces. None of a filled one.
    struct Way {
      std::vector<PhVector2f> points; // a single one is a dot
      bool closed = false;            // on to the first, not there twice
    };
    std::vector<Way> ways{};
    // Filled, and the shape after it is the line around it.
    bool edged = false;
  };
  PhVector2f size{0.0f, 0.0f};
  std::vector<Shape> shapes; // each over the ones before

  // In triangles that lie side by side, so that a picture half faded out does
  // not show what is behind its own shapes. Only what is seen through others is
  // there more than once, the lower first.
  struct Surface {
    std::vector<PhVector2f> points;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> shapes; // of each triangle
  };
  Surface surface() const;

  // Given a thickness (PhMeshExtrude), all shapes as one solid, `scale` metres
  // to a unit, its middle at the origin. The vertices have the picture's
  // colours, the sides those at the edge they are at, or white ones. A shape
  // one sees through more than not adds its colour and no body. `linear`: as
  // light, and not as they are on a screen.
  struct SolidColors {
    bool faces = true;
    bool sides = true;
    bool linear = true;
  };
  PhMeshExtrude::Solid solid(float scale, const PhMeshExtrude::Settings &how,
                             const SolidColors &colors) const;
};
