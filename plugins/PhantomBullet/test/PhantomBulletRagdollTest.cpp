#include "PhBulletProvider.hpp"
#include <PhRagdollStage.hpp>

// A figure that falls, in this engine.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhBulletProvider().createWorld(desc);
}

} // namespace

TEST(PhantomBulletRagdollTest, ItFallsDown) {
  PhRagdollStage::fallsDown(*solver(), false);
  PhRagdollStage::fallsDown(*solver(), true);
}

TEST(PhantomBulletRagdollTest, ItFallsWhenHitHard) {
  PhRagdollStage::fallsWhenHit(*solver(), true);
}

TEST(PhantomBulletRagdollTest, ItStandsALightBlow) {
  PhRagdollStage::fallsWhenHit(*solver(), false);
}

TEST(PhantomBulletRagdollTest, ItGoesOnAndGetsUp) {
  PhRagdollStage::goesOnAndGetsUp(*solver());
}
