#include "PhBulletProvider.hpp"
#include <PhFloatStage.hpp>

// Things in water and on ground, as Bullet works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhBulletProvider().createWorld(desc);
}

} // namespace

TEST(PhantomBulletFloatTest, WhatIsLiftedTwiceLiesHalfUnder) {
  PhFloatStage::floatsHalfUnder(*solver());
}

TEST(PhantomBulletFloatTest, ARaftRightsItself) {
  PhFloatStage::rightsItself(*solver());
}

TEST(PhantomBulletFloatTest, ABuoyRidesTheWaves) {
  PhFloatStage::ridesTheWaves(*solver());
}

TEST(PhantomBulletFloatTest, ThingsStandOnGroundFromAGraph) {
  PhFloatStage::standsOnTheGround(*solver());
}
