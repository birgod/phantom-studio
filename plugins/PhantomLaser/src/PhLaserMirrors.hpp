#pragma once

#include "PhLaserPlan.hpp"

#include <vector>

// Where the beam really is while a projector is told these points over and
// over: its mirrors swing after them as fast as they can without going too far,
// about `lag` seconds behind. The light is as it was told. A likeness, to see
// what the waits at corners and ends are for, and not that of any projector.
std::vector<PhLaserPoint>
phLaserMirrored(const std::vector<PhLaserPoint> &points, int pointRate,
                float lag);
