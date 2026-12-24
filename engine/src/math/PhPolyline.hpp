#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <vector>

// What can be done to a line through points. A closed one goes on from its last
// point to its first, which is not there twice. All of the points are to be
// finite.
namespace PhPolyline {

using Points = std::vector<PhVector2f>;

// No line is given more points than this.
inline constexpr size_t MostPoints = 100000;

PH_API double length(const Points &points, bool closed);

// Each place becomes the average of the line for `radius` to both sides of it,
// measured along the line, so that it does not matter how close the points are.
// It is given more of them where they are too far apart to be round. The ends
// of an open line stay where they are.
PH_API Points smoothed(const Points &points, bool closed, float radius);

// As few of the points as leave none of the others further than `tolerance`
// from the line (Douglas and Peucker).
PH_API Points simplified(const Points &points, bool closed, float tolerance);

// As many points, the same way apart along the line. The first stays, and the
// last of an open line.
PH_API Points resampled(const Points &points, bool closed, size_t count);
// How many of them are about `spacing` apart.
PH_API size_t countFor(const Points &points, bool closed, float spacing);

// Where the line goes at each point, in degrees clockwise from the right with
// y down: half way between how it comes and how it goes on.
PH_API std::vector<float> turns(const Points &points, bool closed);

} // namespace PhPolyline
