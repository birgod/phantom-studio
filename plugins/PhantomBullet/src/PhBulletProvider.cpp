#include "PhBulletProvider.hpp"
#include "PhBulletWorld.hpp"

std::string PhBulletProvider::name() const { return "bullet"; }

PhPhysicsCapabilities PhBulletProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  // Spatial tendons are approximated as distance-limited legs. Fixed tendon
  // joint couplings remain unsupported.
  caps.add(PhPhysicsFeature::RigidBodies)
      .add(PhPhysicsFeature::Joints)
      .add(PhPhysicsFeature::Tendons)
      .add(PhPhysicsFeature::Triggers)
      .add(PhPhysicsFeature::Raycasts)
      .add(PhPhysicsFeature::ContinuousCollision)
      .add(PhPhysicsFeature::FluidDrag)
      .add(PhPhysicsFeature::AxisLocks)
      .add(PhPhysicsFeature::Sleeping)
      .add(PhPhysicsFeature::MaterialCombine)
      .add(PhPhysicsFeature::AerodynamicLift);
  return caps;
}

std::unique_ptr<PhPhysicsWorld>
PhBulletProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhBulletWorld>(desc);
}
