#include "PhJoltProvider.hpp"
#include "PhJoltWorld.hpp"

std::string PhJoltProvider::name() const { return "jolt"; }

PhPhysicsCapabilities PhJoltProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  // No actuators: Jolt has no transmission of its own, and claiming it would
  // let a model load and then behave as if its actuation simply did not exist.
  // Articulations are likewise left out -- constraints are solved individually
  // rather than as a chain. Tendons are claimed but approximated (see
  // PhJoltWorld::createTendons).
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
PhJoltProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhJoltWorld>(desc);
}
