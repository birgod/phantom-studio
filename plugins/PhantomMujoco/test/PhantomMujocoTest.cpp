#include "PhMujocoProvider.hpp"
#include <PhPhysicsWorld.hpp>
#include <gtest/gtest.h>

namespace {

PhPhysicsSceneSnapshot makeFallingBoxSnapshot() {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "mujoco-test";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  snapshot.world.substeps = 1;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.5f, 0.5f, 0.5f};
  snapshot.shapes.push_back(box);

  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
  snapshot.materials.push_back(material);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "collider";
  collider.nodeId = "node";
  collider.shapeId = "box";
  collider.materialId = "mat";
  snapshot.colliders.push_back(collider);

  PhPhysicsBodyDesc body;
  body.bodyId = "body";
  body.nodeId = "node";
  body.motion = PhPhysicsBodyMotion::Dynamic;
  body.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  body.mass = 1.0f;
  snapshot.bodies.push_back(body);

  return snapshot;
}

} // namespace

TEST(PhantomMujocoProviderTest, CreatesMujocoPhysicsWorld) {
  PhMujocoProvider provider;
  EXPECT_EQ(provider.name(), "mujoco");

  const auto caps = provider.capabilities();
  EXPECT_TRUE(caps.rigidBodies);
  EXPECT_TRUE(caps.joints);
  EXPECT_TRUE(caps.articulations);
  EXPECT_TRUE(caps.raycasts);

  auto world = provider.createWorld({});
  ASSERT_NE(world, nullptr);
}

TEST(PhantomMujocoWorldTest, SimulatesDynamicRigidBody) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);

  world->rebuild(snapshot);
  for (int i = 0; i < 8; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  ASSERT_EQ(writeBack.bodies.size(), 1u);
  EXPECT_EQ(writeBack.bodies[0].bodyId, "body");
  EXPECT_TRUE(writeBack.bodies[0].transformIsWorld);
  EXPECT_LT(writeBack.bodies[0].worldTransform.position().y(), 2.0f);
  EXPECT_LT(writeBack.bodies[0].linearVelocity.y(), 0.0f);
}

TEST(PhantomMujocoWorldTest, RaycastsAgainstBody) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);

  world->rebuild(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.0f, 4.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 10.0f;

  auto result = world->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.bodyId, "body");
  EXPECT_EQ(result.closest.nodeId, "node");
  EXPECT_EQ(result.closest.colliderId, "collider");
  EXPECT_NEAR(result.closest.distance, 1.5f, 0.01f);
}

TEST(PhantomMujocoWorldTest, SyncsKinematicBodyAsMocapBody) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Kinematic;

  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  snapshot.bodies[0].worldTransform.setPosition({0.0f, 3.0f, 0.0f});
  world->syncFromScene(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.0f, 5.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 10.0f;

  auto result = world->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.bodyId, "body");
  EXPECT_NEAR(result.closest.distance, 1.5f, 0.01f);
}
