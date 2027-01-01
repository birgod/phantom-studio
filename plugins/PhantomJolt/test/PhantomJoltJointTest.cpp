#include "PhJoltProvider.hpp"
#include <PhJointStage.hpp>

// Joints that stop and that drag, in this engine.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, 0.0f, 0.0f};
  return PhJoltProvider().createWorld(desc);
}

} // namespace

TEST(PhantomJoltJointTest, AKneeBendsOneWay) {
  PhJointStage::bendsOneWay(solver);
}

TEST(PhantomJoltJointTest, AShoulderSwingsSoFar) {
  PhJointStage::swingsSoFar(solver, true);
}

TEST(PhantomJoltJointTest, AJointDrags) { PhJointStage::drags(solver); }
