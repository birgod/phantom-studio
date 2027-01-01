#include "PhJoltProvider.hpp"
#include <PhRagdollStage.hpp>

// A figure that falls, in this engine.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhJoltProvider().createWorld(desc);
}

} // namespace

TEST(PhantomJoltRagdollTest, ItFallsDown) {
  PhRagdollStage::fallsDown(*solver(), false);
  PhRagdollStage::fallsDown(*solver(), true);
}

TEST(PhantomJoltRagdollTest, ItFallsWhenHitHard) {
  PhRagdollStage::fallsWhenHit(*solver(), true);
}

TEST(PhantomJoltRagdollTest, ItStandsALightBlow) {
  PhRagdollStage::fallsWhenHit(*solver(), false);
}

TEST(PhantomJoltRagdollTest, ItGoesOnAndGetsUp) {
  PhRagdollStage::goesOnAndGetsUp(*solver());
}
