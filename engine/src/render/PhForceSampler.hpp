#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSystem.hpp"

#include <vector>

#include <Eigen/Core>

// What the forces of a scene do at one place, worked out on the CPU: for things
// that are few, bodies. The same as shader/particle_forces.hlsli has it for
// particles.
//
// ⚠️ Nothing ends here, whatever a Kill says, and only the GPU knows the air of
// a Field.
class PH_API PhForceSampler {
public:
  struct Pull {
    PhVector3f push = PhVector3f::Zero(); // an acceleration
    // Of the winds: how fast they take one along, a second, all together, and
    // the velocity of each times its own.
    float grip = 0.0f;
    PhVector3f blow = PhVector3f::Zero();
  };

  // `time`, in seconds, is what the swirls change with.
  PhForceSampler(std::vector<PhParticleSystem::Force> forces, double time);
  ~PhForceSampler();
  PhForceSampler(PhForceSampler &&) noexcept;
  PhForceSampler &operator=(PhForceSampler &&) noexcept;

  // In the space the forces are given in.
  Pull at(const PhVector3f &position) const;

private:
  struct Placed {
    PhParticleSystem::Force force;
    PhFalloff::Curve curve;
    Eigen::Matrix4f toForce;
  };
  std::vector<Placed> _placed;
  double _time = 0.0;
};
