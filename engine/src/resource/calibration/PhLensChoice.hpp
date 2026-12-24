#pragma once

#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <string>

class PhResource;

// A camera's lens as a node lets it be chosen: a Lens Calibrator's answer, or a
// Lens read at its rings.

// The assets that can be chosen, one "id<TAB>name" a line.
PH_API std::string phLensOptions();
// Whether the lens chosen has rings to read it at.
PH_API bool phLensReadsRings(const PhResource *lens);
// The lens chosen, `zoom` and `focus` (0..1) saying where its rings are. Not
// valid when nothing was measured yet or it is no lens, and `error` says so.
PH_API PhCameraIntrinsics phChosenLens(const PhResource *lens, float zoom,
                                       float focus, std::string &error);
