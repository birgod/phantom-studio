#include "PhJoltProvider.hpp"
#include <PhSoftBodyStage.hpp>

// Meshes made soft, as Jolt works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhJoltProvider().createWorld(desc);
}

} // namespace

TEST(PhantomJoltSoftBodyTest, ClothHangsFromItsUpperEdge) {
  for (const auto kind : {PhSoftBodyKind::Cloth, PhSoftBodyKind::Silk,
                          PhSoftBodyKind::Leather, PhSoftBodyKind::Rubber})
    PhSoftBodyStage::hangs(*solver(), kind,
                           kind == PhSoftBodyKind::Rubber ? 1.4f : 1.1f);
}

TEST(PhantomJoltSoftBodyTest, ClothFollowsWhatHoldsIt) {
  PhSoftBodyStage::followsWhatHoldsIt(*solver());
}

TEST(PhantomJoltSoftBodyTest, ClothDrapesOverABall) {
  PhSoftBodyStage::drapes(*solver(), 1.0f);
}

TEST(PhantomJoltSoftBodyTest, ACushionLiesOnTheGround) {
  PhSoftBodyStage::bounces(*solver(), PhSoftBodyKind::Cushion, 0.2f);
}

TEST(PhantomJoltSoftBodyTest, JellyLiesOnTheGround) {
  PhSoftBodyStage::bounces(*solver(), PhSoftBodyKind::Jelly, 0.15f);
}

TEST(PhantomJoltSoftBodyTest, ARopeSwings) {
  PhSoftBodyStage::ropeSwings(*solver());
}

TEST(PhantomJoltSoftBodyTest, ClothGoesOnWhenABodyIsAdded) {
  PhSoftBodyStage::goesOnWhenABodyIsAdded(*solver());
}
