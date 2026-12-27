#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <span>
#include <vector>

// How much of a say each of some points has at `at`, one for each and 1 in all:
// a point all of it where it is, and what is between them shared by those
// around. On a line that is between the two next to it. Beyond the outermost it
// is as it is at the edge.
PH_API std::vector<double> phBlendWeights(std::span<const PhVector2f> points,
                                          const PhVector2f &at);
