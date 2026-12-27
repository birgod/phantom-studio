#include "PhBulletProvider.hpp"

#include "PhBulletWorld.hpp"

std::string PhBulletProvider::name() const { return "bullet"; }

PhPhysicsCapabilities PhBulletProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  // Spatial tendons are approximated as distance-limited legs, and joint
  // couplings as a per-step velocity slave (see PhBulletWorld::
  // applyJointCouplings). Actuators are approximated too: a joint target
  // drives Bullet's own constraint motor (Position/Velocity) or a direct
  // torque/force (Motor); a body target (adhesion) pulls toward live contacts
  // each step (see PhBulletWorld::applyJointActuators / applyAdhesion).
  caps.add(PhPhysicsFeature::RigidBodies)
      .add(PhPhysicsFeature::Joints)
      .add(PhPhysicsFeature::Actuators)
      .add(PhPhysicsFeature::Tendons)
      .add(PhPhysicsFeature::Triggers)
      .add(PhPhysicsFeature::Raycasts)
      .add(PhPhysicsFeature::ContinuousCollision)
      .add(PhPhysicsFeature::FluidDrag)
      .add(PhPhysicsFeature::AxisLocks)
      .add(PhPhysicsFeature::Sleeping)
      .add(PhPhysicsFeature::MaterialCombine)
      .add(PhPhysicsFeature::AerodynamicLift)
      .add(PhPhysicsFeature::Deformables)
      .add(PhPhysicsFeature::TactileSensors)
      .add(PhPhysicsFeature::SurfaceVelocity)
      .add(PhPhysicsFeature::Forces);
  return caps;
}

std::unique_ptr<PhPhysicsWorld>
PhBulletProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhBulletWorld>(desc);
}
