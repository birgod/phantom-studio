#include "PhJoltProvider.hpp"
#include <PhBreakStage.hpp>

// Joints that give way and pieces that are glued, as Jolt works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhJoltProvider().createWorld(desc);
}

} // namespace

TEST(PhantomJoltBreakTest, AJointGivesWayToWeight) {
  for (const auto type :
       {PhPhysicsJointType::Fixed, PhPhysicsJointType::Ball,
        PhPhysicsJointType::Hinge, PhPhysicsJointType::Slider})
    PhBreakStage::givesWayToWeight(*solver(), type);
}

TEST(PhantomJoltBreakTest, AJointGivesWayToBending) {
  PhBreakStage::givesWayToBending(*solver());
}

TEST(PhantomJoltBreakTest, WhatBreaksLeavesTheOtherJointsAsTheyAre) {
  PhBreakStage::leavesTheOthersAsTheyAre(*solver());
}

TEST(PhantomJoltBreakTest, WhatBrokeOffIsMet) {
  PhBreakStage::whatBrokeOffIsMet(*solver());
}

TEST(PhantomJoltBreakTest, ABallGoesThroughAWall) {
  PhBreakStage::aBallGoesThroughAWall(*solver(), true);
}

TEST(PhantomJoltBreakTest, ABallBouncesOffAStrongWall) {
  PhBreakStage::aBallGoesThroughAWall(*solver(), false);
}

TEST(PhantomJoltBreakTest, GlueBreaksWhereItFalls) {
  PhBreakStage::breaksWhereItFalls(*solver(), true);
}

TEST(PhantomJoltBreakTest, StrongGlueHoldsWhereItFalls) {
  PhBreakStage::breaksWhereItFalls(*solver(), false);
}

TEST(PhantomJoltBreakTest, GlueShattersByAWord) {
  PhBreakStage::shatters(*solver());
}
