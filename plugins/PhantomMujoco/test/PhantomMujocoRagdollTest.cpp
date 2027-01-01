#include "PhMujocoProvider.hpp"
#include <PhRagdollStage.hpp>

// A figure that falls, in this engine.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhMujocoProvider().createWorld(desc);
}

} // namespace

TEST(PhantomMujocoRagdollTest, ItFallsDown) {
  PhRagdollStage::fallsDown(*solver(), false);
  PhRagdollStage::fallsDown(*solver(), true);
}

TEST(PhantomMujocoRagdollTest, ItFallsWhenHitHard) {
  PhRagdollStage::fallsWhenHit(*solver(), true);
}

TEST(PhantomMujocoRagdollTest, ItStandsALightBlow) {
  PhRagdollStage::fallsWhenHit(*solver(), false);
}

TEST(PhantomMujocoRagdollTest, ItGoesOnAndGetsUp) {
  PhRagdollStage::goesOnAndGetsUp(*solver());
}
