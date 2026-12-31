#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSystem.hpp"

#include <vector>

#include <Eigen/Core>

// What the forces of a scene do at one place, worked out on the CPU: for things
// that are few, bodies. The same as shader/particle_forces.hlsli has it for
// particles.
//
// ⚠️ The air of a Field is that of a moment ago (PhParticleSystem::Force::air).
class PH_API PhForceSampler {
public:
  struct Pull {
    PhVector3f push = PhVector3f::Zero(); // an acceleration
    // Of the winds: how fast they take one along, a second, all together, and
    // the velocity of each times its own.
    float grip = 0.0f;
    PhVector3f blow = PhVector3f::Zero();
    // Of on() alone: an angular acceleration.
    PhVector3f turn = PhVector3f::Zero();
    bool ends = false; // a Kill is there
  };
  // Something that is somewhere and has a size.
  struct Body {
    PhVector3f middle = PhVector3f::Zero();
    // Its own axes, and how far it reaches along each.
    PhQuaternionf rotation;
    PhVector3f half = PhVector3f::Zero();
    PhVector3f velocity = PhVector3f::Zero();
  };

  // `time`, in seconds, is what the swirls change with.
  PhForceSampler(std::vector<PhParticleSystem::Force> forces, double time);
  ~PhForceSampler();
  PhForceSampler(PhForceSampler &&) noexcept;
  PhForceSampler &operator=(PhForceSampler &&) noexcept;

  // In the space the forces are given in.
  Pull at(const PhVector3f &position) const;
  // As one that is as heavy everywhere: what pulls one side of it more than the
  // other turns it.
  Pull on(const Body &body) const;

private:
  struct Placed {
    PhParticleSystem::Force force;
    PhFalloff::Curve curve;
    Eigen::Matrix4f toForce;
  };
  std::vector<Placed> _placed;
  std::vector<Placed> _kills;
  double _time = 0.0;
};
