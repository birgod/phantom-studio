#include "PhJoltProvider.hpp"
#include <PhFloatStage.hpp>

// Things in water and on ground, as Jolt works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhJoltProvider().createWorld(desc);
}

} // namespace

TEST(PhantomJoltFloatTest, WhatIsLiftedTwiceLiesHalfUnder) {
  PhFloatStage::floatsHalfUnder(*solver());
}

TEST(PhantomJoltFloatTest, ARaftRightsItself) {
  PhFloatStage::rightsItself(*solver());
}

TEST(PhantomJoltFloatTest, ABuoyRidesTheWaves) {
  PhFloatStage::ridesTheWaves(*solver());
}

TEST(PhantomJoltFloatTest, ThingsStandOnGroundFromAGraph) {
  PhFloatStage::standsOnTheGround(*solver());
}
