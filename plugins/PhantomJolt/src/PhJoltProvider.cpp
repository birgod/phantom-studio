#include "PhJoltProvider.hpp"

#include "PhJoltWorld.hpp"

std::string PhJoltProvider::name() const { return "jolt"; }

PhPhysicsCapabilities PhJoltProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  // Actuators are approximated, not native: a joint target drives Jolt's own
  // constraint motor (Position/Velocity) or a direct torque/force (Motor); a
  // body target (adhesion) pulls toward live contacts each step (see
  // PhJoltWorld::applyJointActuators / applyAdhesion). Articulations are left
  // out -- constraints are solved individually rather than as a chain.
  // Tendons are claimed but approximated too (see PhJoltWorld::createTendons).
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
PhJoltProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhJoltWorld>(desc);
}
