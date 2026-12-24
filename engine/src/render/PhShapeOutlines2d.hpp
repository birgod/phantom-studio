#pragma once

#include "core/PhVectorPath.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <span>

// The outlines of plain shapes as large as `size`, from (0, 0) on, X to the
// right and Y up. They begin at the top, a rectangle at its top-left corner,
// and go round clockwise. Corners are rounded by a circle of the radius given,
// as far as there is room for it.
namespace PhShapeOutlines2d {

PH_API PhVectorPath rectangle(const PhVector2f &size, float corner);
PH_API PhVectorPath ellipse(const PhVector2f &size);
// Its corners are on the ellipse of that size, one at the top.
PH_API PhVectorPath polygon(const PhVector2f &size, int corners, float corner);
// As many points on that ellipse, and between each two a corner `inner` as far
// from the middle.
PH_API PhVectorPath star(const PhVector2f &size, int points, float inner,
                         float corner);

// Straight from each of them to the next and back to the first, the corners
// rounded.
PH_API PhVectorPath rounded(std::span<const PhVector2f> corners, float radius);

} // namespace PhShapeOutlines2d
