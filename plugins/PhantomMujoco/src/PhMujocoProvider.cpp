#include "PhMujocoProvider.hpp"
#include "PhMujocoWorld.hpp"

std::string PhMujocoProvider::name() const { return "mujoco"; }

PhPhysicsCapabilities PhMujocoProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  caps.rigidBodies = true;
  caps.joints = true;
  caps.articulations = true;
  caps.triggers = true;
  caps.raycasts = true;
  caps.deterministic = true;
  return caps;
}

std::unique_ptr<PhPhysicsWorld>
PhMujocoProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhMujocoWorld>(desc);
}
