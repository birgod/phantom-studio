#include "PhBulletProvider.hpp"
#include <PhSoftBodyStage.hpp>

// Meshes made soft, as Bullet works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhBulletProvider().createWorld(desc);
}

} // namespace

TEST(PhantomBulletSoftBodyTest, ClothHangsFromItsUpperEdge) {
  for (const auto kind : {PhSoftBodyKind::Cloth, PhSoftBodyKind::Silk,
                          PhSoftBodyKind::Leather, PhSoftBodyKind::Rubber})
    PhSoftBodyStage::hangs(*solver(), kind,
                           kind == PhSoftBodyKind::Rubber ? 1.4f : 1.1f);
}

TEST(PhantomBulletSoftBodyTest, ClothFollowsWhatHoldsIt) {
  PhSoftBodyStage::followsWhatHoldsIt(*solver());
}

TEST(PhantomBulletSoftBodyTest, ClothDrapesOverABall) {
  PhSoftBodyStage::drapes(*solver(), 1.0f);
}

TEST(PhantomBulletSoftBodyTest, ACushionLiesOnTheGround) {
  PhSoftBodyStage::bounces(*solver(), PhSoftBodyKind::Cushion, 0.2f);
}

TEST(PhantomBulletSoftBodyTest, JellyLiesOnTheGround) {
  PhSoftBodyStage::bounces(*solver(), PhSoftBodyKind::Jelly, 0.15f);
}

TEST(PhantomBulletSoftBodyTest, ARopeSwings) {
  PhSoftBodyStage::ropeSwings(*solver());
}

TEST(PhantomBulletSoftBodyTest, ClothGoesOnWhenABodyIsAdded) {
  PhSoftBodyStage::goesOnWhenABodyIsAdded(*solver());
}
