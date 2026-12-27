#include "PhMujocoProvider.hpp"

#include "PhMujocoWorld.hpp"

std::string PhMujocoProvider::name() const { return "mujoco"; }

PhPhysicsCapabilities PhMujocoProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  caps.add(PhPhysicsFeature::RigidBodies)
      .add(PhPhysicsFeature::Joints)
      .add(PhPhysicsFeature::Articulations)
      .add(PhPhysicsFeature::Triggers)
      .add(PhPhysicsFeature::Raycasts)
      .add(PhPhysicsFeature::Deterministic)
      .add(PhPhysicsFeature::Actuators)
      .add(PhPhysicsFeature::Tendons)
      .add(PhPhysicsFeature::FluidDrag)
      .add(PhPhysicsFeature::AerodynamicLift)
      .add(PhPhysicsFeature::Deformables)
      .add(PhPhysicsFeature::TactileSensors)
      .add(PhPhysicsFeature::SurfaceVelocity)
      .add(PhPhysicsFeature::Forces);
  return caps;
}

std::unique_ptr<PhPhysicsWorld>
PhMujocoProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhMujocoWorld>(desc);
}
