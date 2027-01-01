#include "PhMujocoProvider.hpp"
#include <PhJointStage.hpp>

// Joints that stop and that drag, in this engine.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, 0.0f, 0.0f};
  return PhMujocoProvider().createWorld(desc);
}

} // namespace

TEST(PhantomMujocoJointTest, AKneeBendsOneWay) {
  PhJointStage::bendsOneWay(solver);
}

TEST(PhantomMujocoJointTest, AShoulderSwingsSoFar) {
  // It has one limit for both.
  PhJointStage::swingsSoFar(solver, false);
}

TEST(PhantomMujocoJointTest, AJointDrags) { PhJointStage::drags(solver); }
