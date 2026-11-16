#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <optional>

// A two-bone limb -- shoulder `a`, elbow `b`, hand `c` (or hip, knee, ankle)
// -- put on `target`, in closed form. The bones keep their lengths; a target
// out of reach gets the limb pointed at it, as straight as it goes and still
// bent a hair so that the elbow keeps a direction.
//
// The limb bends in the plane it bends in now, or with a `pole`, in the plane
// through the shoulder, the target and the pole. Everything is in one frame
// (world, usually), positions and the two bones' rotations alike; what comes
// back is the two bones' new rotations in it.
struct PhTwoBoneIkSolution {
  PhQuaterniond upper;
  PhQuaterniond lower;
};

PH_API PhTwoBoneIkSolution
phSolveTwoBoneIk(const PhVector3d &a, const PhVector3d &b, const PhVector3d &c,
                 const PhQuaterniond &upper, const PhQuaterniond &lower,
                 const PhVector3d &target,
                 const std::optional<PhVector3d> &pole = std::nullopt);
