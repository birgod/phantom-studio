#include "PhJoltProvider.hpp"
#include "PhJoltWorld.hpp"

std::string PhJoltProvider::name() const { return "jolt"; }

PhPhysicsCapabilities PhJoltProvider::capabilities() const {
  PhPhysicsCapabilities caps;
  caps.rigidBodies = true;
  caps.triggers = true;
  caps.raycasts = true;
  caps.continuousCollision = true;
  return caps;
}

std::unique_ptr<PhPhysicsWorld>
PhJoltProvider::createWorld(const PhPhysicsWorldDesc &desc) {
  return std::make_unique<PhJoltWorld>(desc);
}
