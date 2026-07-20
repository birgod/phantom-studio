#include "PhJoltProvider.hpp"
#include <PhMesh3d.hpp>
#include <PhPhysicsWorld.hpp>
#include <gtest/gtest.h>
#include <memory>

namespace {

PhPhysicsSceneSnapshot makeFallingBoxSnapshot() {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "jolt-test";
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
  collider.bodyId = "body";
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

TEST(PhantomJoltProviderTest, CreatesJoltPhysicsWorld) {
  PhJoltProvider provider;
  EXPECT_EQ(provider.name(), "jolt");

  const auto caps = provider.capabilities();
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::RigidBodies));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Raycasts));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Triggers));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Joints));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Tendons));
  // Not claimed: nothing here drives a transmission.
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::Actuators));

  auto world = provider.createWorld({});
  ASSERT_NE(world, nullptr);
}

TEST(PhantomJoltWorldTest, SimulatesDynamicRigidBody) {
  PhJoltProvider provider;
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

TEST(PhantomJoltWorldTest, RaycastsAgainstBody) {
  PhJoltProvider provider;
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

// A hinge holds its body to a fixed parent. Without constraints the body is
// simply unattached and falls away, which is what the backend did before.
TEST(PhantomJoltWorldTest, HingeHoldsBodyToItsParent) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "anchor-collider";
  anchorCollider.nodeId = "anchor-node";
  anchorCollider.bodyId = "anchor";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "mat";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsJointDesc joint;
  joint.jointId = "hinge";
  joint.bodyId = "body";
  joint.connectedBodyId = "anchor";
  joint.type = PhPhysicsJointType::Hinge;
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  for (int i = 0; i < 180; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      box = &b;
  ASSERT_NE(box, nullptr);

  // Held near the anchor rather than falling away for three seconds.
  EXPECT_GT(box->worldTransform.position().y(), 0.0f);
}

// Shapes Jolt has no direct equivalent for still have to collide as something
// close, not vanish: a body whose only shape is dropped has no collider at all.
TEST(PhantomJoltWorldTest, ApproximatesShapesItLacks) {
  for (const auto type :
       {PhCollisionShapeType::Ellipsoid, PhCollisionShapeType::Plane}) {
    PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
    snapshot.shapes[0].type = type;
    snapshot.shapes[0].halfExtents = {0.4f, 0.2f, 0.3f};

    PhJoltProvider provider;
    auto world = provider.createWorld(snapshot.world);
    ASSERT_NE(world, nullptr);
    world->rebuild(snapshot);
    for (int i = 0; i < 10; ++i)
      world->step(1.0 / 60.0);

    PhPhysicsWriteBack wb;
    world->writeBack(wb);
    EXPECT_FALSE(wb.bodies.empty())
        << "shape type " << static_cast<int>(type) << " produced no body";
  }
}

// Mesh colliders arrive as geometry, not just an id, so the backend can build
// the hull itself rather than substituting a box.
TEST(PhantomJoltWorldTest, BuildsConvexHullFromMeshGeometry) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();

  auto mesh = std::make_shared<PhMesh3d>();
  const PhMesh3d::Vertex tetrahedron[4] = {
      {{0.0f, 0.0f, 0.0f}, {}, {}, {}},
      {{0.4f, 0.0f, 0.0f}, {}, {}, {}},
      {{0.0f, 0.4f, 0.0f}, {}, {}, {}},
      {{0.0f, 0.0f, 0.4f}, {}, {}, {}},
  };
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(tetrahedron),
                  sizeof(tetrahedron)),
      4);
  snapshot.shapes[0].type = PhCollisionShapeType::ConvexHull;
  snapshot.shapes[0].mesh = mesh;

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty()) << "the mesh collider was dropped";
  // It fell, so it had mass and a shape rather than being an empty body.
  EXPECT_LT(wb.bodies[0].worldTransform.position().y(), 2.0f);
}

// A ground plane has to be flat. Phantom states a plane's surface normal as
// local +Y; reading it as anything else stands the ground on its edge and
// everything falls straight past it -- which is exactly what happened before
// the importer applied its basis change to colliders as well as visuals.
TEST(PhantomJoltWorldTest, BodyLandsOnAGroundPlane) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();

  PhCollisionShapeDesc ground;
  ground.shapeId = "ground";
  ground.type = PhCollisionShapeType::Plane;
  ground.halfExtents = {5.0f, 0.05f, 5.0f};
  snapshot.shapes.push_back(ground);

  PhPhysicsColliderDesc groundCollider;
  groundCollider.colliderId = "ground-collider";
  groundCollider.nodeId = "ground-node";
  groundCollider.bodyId = "ground-body";
  groundCollider.shapeId = "ground";
  groundCollider.materialId = "mat";
  snapshot.colliders.push_back(groundCollider);

  PhPhysicsBodyDesc groundBody;
  groundBody.bodyId = "ground-body";
  groundBody.nodeId = "ground-node";
  groundBody.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(groundBody);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      box = &b;
  ASSERT_NE(box, nullptr);

  // Resting on the surface (half-extent 0.5 above it), not somewhere below.
  EXPECT_NEAR(box->worldTransform.position().y(), 0.5f, 0.1f);
}

// A tendon is a cord: it lets the bodies approach freely but not separate past
// its length. Without one a tethered body simply drifts away.
TEST(PhantomJoltWorldTest, TendonTethersABodyWithinItsLength) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 4.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "anchor-collider";
  anchorCollider.nodeId = "anchor-node";
  anchorCollider.bodyId = "anchor";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "mat";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "cord";
  tendon.attachments = {{"anchor", {}}, {"body", {}}};
  tendon.minLength = 0.0f;
  tendon.maxLength = 3.0f;
  snapshot.tendons.push_back(tendon);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      box = &b;
  ASSERT_NE(box, nullptr);

  // Hanging at the cord's length below the anchor, not five seconds of falling.
  EXPECT_GT(box->worldTransform.position().y(), 4.0f - 3.5f);
}

// A routed cord has no Jolt equivalent, so each leg becomes its own constraint
// and the length budget is split between them. The approximation still has to
// hold the far end within reach rather than dropping the waypoints.
TEST(PhantomJoltWorldTest, RoutedTendonStillHoldsTheFarEnd) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();

  auto addBody = [&](const char *id, const char *node, float y,
                     PhPhysicsBodyMotion motion) {
    PhPhysicsBodyDesc body;
    body.bodyId = id;
    body.nodeId = node;
    body.motion = motion;
    body.mass = 1.0f;
    body.worldTransform.setPosition({0.0f, y, 0.0f});
    snapshot.bodies.push_back(body);

    PhPhysicsColliderDesc collider;
    collider.colliderId = std::string(id) + "-collider";
    collider.nodeId = node;
    collider.bodyId = id;
    collider.shapeId = "box";
    collider.materialId = "mat";
    snapshot.colliders.push_back(collider);
  };
  addBody("anchor", "anchor-node", 6.0f, PhPhysicsBodyMotion::Static);
  addBody("middle", "middle-node", 4.0f, PhPhysicsBodyMotion::Dynamic);

  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "routed";
  tendon.attachments = {{"anchor", {}}, {"middle", {}}, {"body", {}}};
  tendon.minLength = 0.0f;
  tendon.maxLength = 4.0f;
  snapshot.tendons.push_back(tendon);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      box = &b;
  ASSERT_NE(box, nullptr);

  // Still on the cord: five seconds of free fall would be far below this.
  EXPECT_GT(box->worldTransform.position().y(), -2.0f);
}
