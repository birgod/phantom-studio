#include "PhMujocoProvider.hpp"
#include <PhSoftBodyStage.hpp>

// Meshes made soft, as Mujoco works them out.
namespace {

std::unique_ptr<PhPhysicsWorld> solver() {
  PhPhysicsWorldDesc desc;
  desc.gravity = {0.0f, -9.80665f, 0.0f};
  return PhMujocoProvider().createWorld(desc);
}

} // namespace

TEST(PhantomMujocoSoftBodyTest, ClothHangsFromItsUpperEdge) {
  for (const auto kind : {PhSoftBodyKind::Cloth, PhSoftBodyKind::Silk,
                          PhSoftBodyKind::Leather, PhSoftBodyKind::Rubber})
    PhSoftBodyStage::hangs(*solver(), kind,
                           kind == PhSoftBodyKind::Rubber ? 1.4f : 1.1f);
}

TEST(PhantomMujocoSoftBodyTest, ClothFollowsWhatHoldsIt) {
  PhSoftBodyStage::followsWhatHoldsIt(*solver());
}

TEST(PhantomMujocoSoftBodyTest, ClothDrapesOverABall) {
  PhSoftBodyStage::drapes(*solver(), 1.0f);
}

TEST(PhantomMujocoSoftBodyTest, ACushionLiesOnTheGround) {
  PhSoftBodyStage::bounces(*solver(), PhSoftBodyKind::Cushion, 0.2f);
}

TEST(PhantomMujocoSoftBodyTest, JellyLiesOnTheGround) {
  PhSoftBodyStage::bounces(*solver(), PhSoftBodyKind::Jelly, 0.15f);
}

TEST(PhantomMujocoSoftBodyTest, ARopeSwings) {
  PhSoftBodyStage::ropeSwings(*solver());
}
