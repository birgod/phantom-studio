#include "PhBulletProvider.hpp"
#include <PhJointStage.hpp>

// Joints that stop and that drag, in this engine.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, 0.0f, 0.0f};
  return PhBulletProvider().createWorld(desc);
}

} // namespace

TEST(PhantomBulletJointTest, AKneeBendsOneWay) {
  PhJointStage::bendsOneWay(solver);
}

TEST(PhantomBulletJointTest, AShoulderSwingsSoFar) {
  PhJointStage::swingsSoFar(solver, true);
}

TEST(PhantomBulletJointTest, AJointDrags) { PhJointStage::drags(solver); }
