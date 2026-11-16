#pragma once

#include "physics/PhPhysicsTypes.hpp"
#include "reflection/PhApi.hpp"

// Advance the muscle's activation state by one simulation substep.
PH_API float phPhysicsMuscleActivation(const PhPhysicsMuscleDesc &muscle,
                                       float control, float activation,
                                       float timestep);

// Return positive cable tension for the current transmission state.
PH_API float phPhysicsMuscleTension(const PhPhysicsMuscleDesc &muscle,
                                    float length, float velocity,
                                    float activation);
