#include "PhJoltProvider.hpp"
#include "PhJoltWorld.hpp"

std::string PhJoltProvider::name() const { return "jolt"; }

PhPhysicsCapabilities PhJoltProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  // No joints, actuators or tendons: PhJoltWorld does not build them yet, and
  // claiming them would let a model load and then behave as if its constraints
  // simply did not exist.
  caps.add(PhPhysicsFeature::RigidBodies)
      .add(PhPhysicsFeature::Triggers)
      .add(PhPhysicsFeature::Raycasts)
      .add(PhPhysicsFeature::ContinuousCollision);
  return caps;
}

std::unique_ptr<PhPhysicsWorld>
PhJoltProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhJoltWorld>(desc);
}
