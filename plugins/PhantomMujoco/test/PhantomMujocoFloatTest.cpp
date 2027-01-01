#include "PhMujocoProvider.hpp"
#include <PhFloatStage.hpp>

// Things in water and on ground, as MuJoCo works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhMujocoProvider().createWorld(desc);
}

} // namespace

TEST(PhantomMujocoFloatTest, WhatIsLiftedTwiceLiesHalfUnder) {
  PhFloatStage::floatsHalfUnder(*solver());
}

TEST(PhantomMujocoFloatTest, ARaftRightsItself) {
  PhFloatStage::rightsItself(*solver());
}

TEST(PhantomMujocoFloatTest, ABuoyRidesTheWaves) {
  PhFloatStage::ridesTheWaves(*solver());
}

TEST(PhantomMujocoFloatTest, ThingsStandOnGroundFromAGraph) {
  PhFloatStage::standsOnTheGround(*solver());
}
