#pragma once

#include "math/PhMatrix.hpp"
#include "render/PhParticleSystem.hpp"

#include <cstdint>
#include <vector>

class PhNode3d;

// What of a scene acts on the particles or the smoke of `node`, in the space
// that `space` takes to the world.

// The colliders of the layers in `mask`, those nearest to the node, as many as
// PhParticleSystem::MaxColliders.
std::vector<PhParticleSystem::Collider>
phCollidersNear(const PhNode3d &node, uint32_t mask, const PhMatrix4f &space);

// The Particle Forces of the groups in `mask`.
std::vector<PhParticleSystem::Force>
phForcesOn(const PhNode3d &node, uint32_t mask, const PhMatrix4f &space);
// The same in the world, for a PhForceSampler.
std::vector<PhParticleSystem::Force> phForcesOnBodies(const PhNode3d &node,
                                                      uint32_t mask);
