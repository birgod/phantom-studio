#include "PhMujocoProvider.hpp"
#include <PhBreakStage.hpp>

// Joints that give way and pieces that are glued, as MuJoCo works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhMujocoProvider().createWorld(desc);
}

} // namespace

TEST(PhantomMujocoBreakTest, AJointGivesWayToWeight) {
  for (const auto type :
       {PhPhysicsJointType::Fixed, PhPhysicsJointType::Ball,
        PhPhysicsJointType::Hinge, PhPhysicsJointType::Slider})
    PhBreakStage::givesWayToWeight(*solver(), type);
}

TEST(PhantomMujocoBreakTest, AJointGivesWayToBending) {
  PhBreakStage::givesWayToBending(*solver());
}

TEST(PhantomMujocoBreakTest, WhatBreaksLeavesTheOtherJointsAsTheyAre) {
  PhBreakStage::leavesTheOthersAsTheyAre(*solver());
}

TEST(PhantomMujocoBreakTest, WhatBrokeOffIsMet) {
  PhBreakStage::whatBrokeOffIsMet(*solver());
}

TEST(PhantomMujocoBreakTest, ABallGoesThroughAWall) {
  // Its contacts give, and the pieces wedge each other: one of 4 kg gets
  // through or not by where it hits, to the tenth of a millimetre.
  PhBreakStage::aBallGoesThroughAWall(*solver(), true, 8.0f);
}

TEST(PhantomMujocoBreakTest, ABallBouncesOffAStrongWall) {
  PhBreakStage::aBallGoesThroughAWall(*solver(), false);
}

TEST(PhantomMujocoBreakTest, GlueBreaksWhereItFalls) {
  PhBreakStage::breaksWhereItFalls(*solver(), true);
}

TEST(PhantomMujocoBreakTest, StrongGlueHoldsWhereItFalls) {
  PhBreakStage::breaksWhereItFalls(*solver(), false);
}

TEST(PhantomMujocoBreakTest, GlueShattersByAWord) {
  PhBreakStage::shatters(*solver());
}
