#pragma once

#include "PhVrmModel.hpp"
#include "PhVrmSpring.hpp"

#include <memory>
#include <span>
#include <string>
#include <vector>

#include <Eigen/Geometry>

class PhPhysicsWorld;

// Spring chains swayed by a physics backend instead of VRM's own verlet. Each
// joint's tail is a small ball that does not turn, held at its bone's length
// from the one before by a cord (a tendon); forces (Wrench actuators) pull it
// back towards where it rests from the bone above and down by its gravity;
// damping is its drag; the avatar's colliders keep it out by collision. It
// sways as the backend does, not exactly as the VRM's author tuned it, and it
// feels the avatar move through the world (a spring's centre is not used).
class PhVrmSpringPhysics {
public:
  struct Chain {
    // The first joint's head, where the avatar holds the chain.
    Eigen::Vector3d root = Eigen::Vector3d::Zero();
    // Each joint's tail, from the head before it, as the pose under has it:
    // the bones' rest, turned however the avatar is.
    std::vector<Eigen::Vector3d> rest;
    std::vector<PhVrmSpringJoint> joints;
    std::vector<int> colliders;
  };

  // A world of the named backend; null when it has none (or none of that
  // name).
  static std::unique_ptr<PhVrmSpringPhysics>
  create(const std::string &backend, const std::vector<Chain> &chains,
         std::span<const PhVrmSpringShape> colliders);
  ~PhVrmSpringPhysics();

  PhVrmSpringPhysics(const PhVrmSpringPhysics &) = delete;
  PhVrmSpringPhysics &operator=(const PhVrmSpringPhysics &) = delete;

  // On by `dt`: the roots, rests and colliders as they are now.
  void step(double dt, const std::vector<Chain> &chains,
            std::span<const PhVrmSpringShape> colliders);
  // Each chain's tails, in the world.
  const std::vector<std::vector<Eigen::Vector3d>> &tails() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  PhVrmSpringPhysics();
};
