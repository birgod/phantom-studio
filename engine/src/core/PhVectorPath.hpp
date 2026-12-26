#pragma once

#include "core/PhOutlines.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

// From places of a path to those of a picture: X = m0 x + m2 y + m4 and
// Y = m1 x + m3 y + m5.
using PhVectorTransform = std::array<float, 6>;

namespace PhVectorTransforms {

inline constexpr PhVectorTransform kIdentity{1.0f, 0.0f, 0.0f,
                                             1.0f, 0.0f, 0.0f};

PH_API PhVector2f moved(const PhVectorTransform &m, const PhVector2f &p);
// First `a`, then `b`.
PH_API PhVectorTransform joined(const PhVectorTransform &a,
                                const PhVectorTransform &b);
// Nothing where all of it falls on a line.
PH_API std::optional<PhVectorTransform> inverted(const PhVectorTransform &m);
// How much larger things become, taken over both directions.
PH_API float scaleOf(const PhVectorTransform &m);
// Whether a circle stays one.
PH_API bool keepsCircles(const PhVectorTransform &m);
// What a circle of radius 1 becomes.
struct Ellipse {
  PhVector2f axis{1.0f, 0.0f};  // which way it is longest, of length 1
  PhVector2f radii{1.0f, 1.0f}; // that way and across it
};
PH_API Ellipse ellipseOf(const PhVectorTransform &m);
// Turned and scaled about `anchor`, which goes to `to`.
PH_API PhVectorTransform placing(const PhVector2f &anchor, const PhVector2f &to,
                                 float degrees, const PhVector2f &scale);

} // namespace PhVectorTransforms

// Lines and curves, as they are drawn and not yet cut into pieces.
struct PH_API PhVectorPath {
  // Move and Line take one point, Cubic three: its two handles and its end.
  enum class Step : uint8_t { Move, Line, Cubic, Close };
  std::vector<Step> steps;
  std::vector<PhVector2f> points;

  PhVectorPath &moveTo(const PhVector2f &to);
  PhVectorPath &lineTo(const PhVector2f &to);
  PhVectorPath &cubicTo(const PhVector2f &a, const PhVector2f &b,
                        const PhVector2f &to);
  PhVectorPath &close();
  static PhVectorPath rect(float x, float y, float width, float height);
  static PhVectorPath ellipse(const PhVector2f &middle,
                              const PhVector2f &radii);

  // What it reaches from and to, its curves and not their handles; nothing
  // without a point.
  struct Bounds {
    PhVector2f least, most;
  };
  std::optional<Bounds> bounds(const PhVectorTransform &m) const;

  // With its curves as short lines, none further off than `tolerance` in the
  // places it is moved to. A closed one does not have its first point again.
  struct Line {
    PhOutlines::Outline points;
    bool closed = false;
  };
  std::vector<Line> lines(const PhVectorTransform &m, float tolerance) const;
};

// How the line along a path is drawn.
struct PhVectorPen : PhOutlines::Pen {
  // Drawn and left out in turn, from `dashOffset` into them on.
  std::vector<float> dashes;
  float dashOffset = 0.0f;
};
