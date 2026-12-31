#include "PhBulletProvider.hpp"
#include <PhBreakStage.hpp>

// Joints that give way and pieces that are glued, as Bullet works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhBulletProvider().createWorld(desc);
}

} // namespace

TEST(PhantomBulletBreakTest, AJointGivesWayToWeight) {
  for (const auto type :
       {PhPhysicsJointType::Fixed, PhPhysicsJointType::Ball,
        PhPhysicsJointType::Hinge, PhPhysicsJointType::Slider})
    PhBreakStage::givesWayToWeight(*solver(), type);
}

TEST(PhantomBulletBreakTest, AJointGivesWayToBending) {
  PhBreakStage::givesWayToBending(*solver());
}

TEST(PhantomBulletBreakTest, WhatBreaksLeavesTheOtherJointsAsTheyAre) {
  PhBreakStage::leavesTheOthersAsTheyAre(*solver());
}

TEST(PhantomBulletBreakTest, WhatBrokeOffIsMet) {
  PhBreakStage::whatBrokeOffIsMet(*solver());
}

TEST(PhantomBulletBreakTest, ABallGoesThroughAWall) {
  PhBreakStage::aBallGoesThroughAWall(*solver(), true);
}

TEST(PhantomBulletBreakTest, ABallBouncesOffAStrongWall) {
  PhBreakStage::aBallGoesThroughAWall(*solver(), false);
}

TEST(PhantomBulletBreakTest, GlueBreaksWhereItFalls) {
  PhBreakStage::breaksWhereItFalls(*solver(), true);
}

TEST(PhantomBulletBreakTest, StrongGlueHoldsWhereItFalls) {
  PhBreakStage::breaksWhereItFalls(*solver(), false);
}

TEST(PhantomBulletBreakTest, GlueShattersByAWord) {
  PhBreakStage::shatters(*solver());
}
