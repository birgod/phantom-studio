#include "PhBulletPlugin.hpp"
#include "PhBulletProvider.hpp"
#include <PhEngine.hpp>
#include <PhPhysicsServer.hpp>
#include <PhPhysicsWorld.hpp>
#include <cmath>
#include <gtest/gtest.h>
#include <numbers>

namespace {
PhPhysicsSceneSnapshot makeFallingBoxSnapshot() {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "bullet-test";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};

  PhCollisionShapeDesc shape;
  shape.shapeId = "box";
  shape.type = PhCollisionShapeType::Box;
  shape.halfExtents = {0.5f, 0.5f, 0.5f};
  snapshot.shapes.push_back(shape);

  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  material.friction = 0.6f;
  snapshot.materials.push_back(material);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "box-collider";
  collider.nodeId = "box-node";
  collider.bodyId = "box-body";
  collider.shapeId = "box";
  collider.materialId = "material";
  snapshot.colliders.push_back(collider);

  PhPhysicsBodyDesc body;
  body.bodyId = "box-body";
  body.nodeId = "box-node";
  body.motion = PhPhysicsBodyMotion::Dynamic;
  body.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  snapshot.bodies.push_back(body);
  return snapshot;
}

const PhPhysicsBodyWriteBack *findBody(const PhPhysicsWriteBack &writeBack,
                                       const std::string &bodyId) {
  for (const auto &body : writeBack.bodies)
    if (body.bodyId == bodyId)
      return &body;
  return nullptr;
}

void addGround(PhPhysicsSceneSnapshot &snapshot) {
  PhCollisionShapeDesc ground;
  ground.shapeId = "ground";
  ground.type = PhCollisionShapeType::Plane;
  snapshot.shapes.push_back(ground);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "ground-collider";
  collider.nodeId = "ground-node";
  collider.bodyId = "ground-body";
  collider.shapeId = "ground";
  collider.materialId = "material";
  snapshot.colliders.push_back(collider);

  PhPhysicsBodyDesc body;
  body.bodyId = "ground-body";
  body.nodeId = "ground-node";
  body.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(body);
}
} // namespace

TEST(PhantomBulletProviderTest, CreatesBulletPhysicsWorld) {
  PhBulletProvider provider;
  EXPECT_EQ(provider.name(), "bullet");
  const auto capabilities = provider.capabilities();
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::RigidBodies));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Joints));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Tendons));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Triggers));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Raycasts));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::ContinuousCollision));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::FluidDrag));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::AxisLocks));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Sleeping));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::MaterialCombine));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::AerodynamicLift));
  EXPECT_FALSE(capabilities.supports(PhPhysicsFeature::Actuators));
  EXPECT_NE(provider.createWorld({}), nullptr);
}

TEST(PhantomBulletPluginTest, RegistersAndUnregistersProvider) {
  auto server = std::make_unique<PhPhysicsServer>();
  ASSERT_TRUE(server->initialize());
  auto *serverPtr = server.get();
  PhEngine::getInstance().registerSubsystem<PhPhysicsServer>(std::move(server));

  PhBulletPlugin plugin;
  EXPECT_TRUE(plugin.initialize());
  EXPECT_TRUE(serverPtr->hasProvider("bullet"));
  plugin.finalize();
  EXPECT_FALSE(serverPtr->hasProvider("bullet"));

  PhEngine::getInstance().finalize();
}

TEST(PhantomBulletWorldTest, SimulatesDynamicRigidBody) {
  PhBulletProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 10; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_TRUE(body->transformIsWorld);
  EXPECT_LT(body->worldTransform.position().y(), 2.0f);
  EXPECT_LT(body->linearVelocity.y(), 0.0f);
}

TEST(PhantomBulletWorldTest, RaycastsAgainstBody) {
  PhBulletProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.0f, 4.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 10.0f;
  const auto result = world->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.bodyId, "box-body");
  EXPECT_EQ(result.closest.nodeId, "box-node");
  EXPECT_EQ(result.closest.colliderId, "box-collider");
  EXPECT_NEAR(result.closest.distance, 1.5f, 0.01f);
  EXPECT_NEAR(result.closest.normal.y(), 1.0f, 0.01f);

  query.mask = 2;
  EXPECT_FALSE(world->raycast(query).hit);
}

TEST(PhantomBulletWorldTest, RepresentsEllipsoidAxes) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.shapes[0].type = PhCollisionShapeType::Ellipsoid;
  snapshot.shapes[0].halfExtents = {0.2f, 0.8f, 0.3f};
  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);

  PhPhysicsRaycastQuery vertical;
  vertical.origin = {0.0f, 4.0f, 0.0f};
  vertical.direction = {0.0f, -1.0f, 0.0f};
  vertical.distance = 10.0f;
  PhPhysicsRaycastQuery horizontal;
  horizontal.origin = {2.0f, 2.0f, 0.0f};
  horizontal.direction = {-1.0f, 0.0f, 0.0f};
  horizontal.distance = 10.0f;

  const auto verticalHit = world->raycast(vertical);
  const auto horizontalHit = world->raycast(horizontal);
  ASSERT_TRUE(verticalHit.hit);
  ASSERT_TRUE(horizontalHit.hit);
  EXPECT_LT(verticalHit.closest.distance, horizontalHit.closest.distance);
  EXPECT_NEAR(verticalHit.closest.distance, 1.2f, 0.08f);
  EXPECT_NEAR(horizontalHit.closest.distance, 1.8f, 0.08f);
}

TEST(PhantomBulletWorldTest, BodyLandsAndPublishesContact) {
  PhBulletProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  addGround(snapshot);
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->worldTransform.position().y(), 0.5f, 0.1f);

  const auto contacts = world->drainContactEvents();
  EXPECT_FALSE(contacts.empty());
  EXPECT_TRUE(world->drainContactEvents().empty());
}

TEST(PhantomBulletWorldTest, HingeHoldsBodyToParent) {
  auto snapshot = makeFallingBoxSnapshot();

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor-body";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "anchor-collider";
  anchorCollider.nodeId = "anchor-node";
  anchorCollider.bodyId = "anchor-body";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "material";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsJointDesc hinge;
  hinge.jointId = "hinge";
  hinge.bodyId = "box-body";
  hinge.connectedBodyId = "anchor-body";
  hinge.type = PhPhysicsJointType::Hinge;
  hinge.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(hinge);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 180; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_GT(body->worldTransform.position().y(), 0.0f);
}

TEST(PhantomBulletWorldTest, TendonTethersABodyWithinItsLength) {
  auto snapshot = makeFallingBoxSnapshot();

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor-body";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 4.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "anchor-collider";
  anchorCollider.nodeId = "anchor-node";
  anchorCollider.bodyId = "anchor-body";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "material";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "cord";
  tendon.attachments = {{"anchor-body", {}}, {"box-body", {}}};
  tendon.maxLength = 3.0f;
  snapshot.tendons.push_back(tendon);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_GT(body->worldTransform.position().y(), 0.5f);
}

TEST(PhantomBulletWorldTest, OffCenterTendonTurnsTheTetheredBody) {
  auto snapshot = makeFallingBoxSnapshot();

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor-body";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 4.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "anchor-collider";
  anchorCollider.nodeId = "anchor-node";
  anchorCollider.bodyId = "anchor-body";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "material";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "off-center-cord";
  tendon.attachments = {{"anchor-body", {}}, {"box-body", {0.5f, 0.0f, 0.0f}}};
  tendon.maxLength = 3.0f;
  snapshot.tendons.push_back(tendon);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_GT(body->worldTransform.rotation().angularDistance(
                PhQuaternionf::Identity()),
            0.2f);
  EXPECT_TRUE(std::isfinite(body->angularVelocity.x()));
  EXPECT_TRUE(std::isfinite(body->angularVelocity.y()));
  EXPECT_TRUE(std::isfinite(body->angularVelocity.z()));
  EXPECT_LT(body->angularVelocity.norm(), 50.0f);
}

TEST(PhantomBulletWorldTest, SyncsKinematicTransform) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Kinematic;
  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);

  snapshot.bodies[0].worldTransform.setPosition({3.0f, 4.0f, 5.0f});
  world->syncFromScene(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_TRUE(body->worldTransform.position().isApprox({3.0f, 4.0f, 5.0f}));
}

TEST(PhantomBulletWorldTest, OverlappingThinCardsDoNotGainKineticEnergy) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.0f, 0.0f});

  auto secondBody = snapshot.bodies[0];
  secondBody.bodyId = "second-body";
  secondBody.nodeId = "second-node";
  secondBody.worldTransform.setPosition({0.0f, 0.0004f, 0.0f});
  snapshot.bodies.push_back(secondBody);
  auto secondCollider = snapshot.colliders[0];
  secondCollider.bodyId = secondBody.bodyId;
  secondCollider.nodeId = secondBody.nodeId;
  secondCollider.colliderId = "second-collider";
  snapshot.colliders.push_back(secondCollider);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *first = findBody(writeBack, "box-body");
  const auto *second = findBody(writeBack, "second-body");
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_LT(first->linearVelocity.norm(), 0.005f);
  EXPECT_LT(second->linearVelocity.norm(), 0.005f);
}

TEST(PhantomBulletWorldTest, AirDragSlowsAThinCard) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 10.0f, 0.0f});

  PhBulletProvider provider;
  auto vacuumWorld = provider.createWorld(snapshot.world);
  vacuumWorld->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    vacuumWorld->step(1.0 / 60.0);
  PhPhysicsWriteBack vacuumWriteBack;
  vacuumWorld->writeBack(vacuumWriteBack);

  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  auto airWorld = provider.createWorld(snapshot.world);
  airWorld->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    airWorld->step(1.0 / 60.0);
  PhPhysicsWriteBack airWriteBack;
  airWorld->writeBack(airWriteBack);

  const auto *vacuum = findBody(vacuumWriteBack, "box-body");
  const auto *air = findBody(airWriteBack, "box-body");
  ASSERT_NE(vacuum, nullptr);
  ASSERT_NE(air, nullptr);
  EXPECT_GT(air->worldTransform.position().y(),
            vacuum->worldTransform.position().y() + 1.0f);
  EXPECT_LT(std::abs(air->linearVelocity.y()),
            std::abs(vacuum->linearVelocity.y()));
}

TEST(PhantomBulletWorldTest, AerodynamicMagnusLiftDeflectsAThinCard) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.032f, 0.00035f};
  auto &body = snapshot.bodies[0];
  body.mass = 0.000184f;
  body.linearVelocity = {1.0f, 0.0f, 0.0f};
  body.angularVelocity = {0.0f, 50.0f, 0.0f};
  body.fluidModel = PhPhysicsFluidModel::Aerodynamic;
  body.bluntDrag = 0.0f;
  body.slenderDrag = 0.0f;
  body.angularDrag = 0.0f;
  body.kuttaLift = 0.0f;
  body.magnusLift = 1.0f;
  body.sleepEnabled = false;

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(0.2);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *result = findBody(writeBack, "box-body");
  ASSERT_NE(result, nullptr);
  EXPECT_LT(result->worldTransform.position().z(), -0.002f);
}

TEST(PhantomBulletWorldTest, FluidCardSettlesOnGround) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.1f, 0.0f});
  addGround(snapshot);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 360; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack settledWriteBack;
  world->writeBack(settledWriteBack);
  const auto *settled = findBody(settledWriteBack, "box-body");
  ASSERT_NE(settled, nullptr);
  const float settledY = settled->worldTransform.position().y();
  EXPECT_LT(settled->linearVelocity.norm(), 0.01f);
  EXPECT_LT(settled->angularVelocity.norm(), 0.05f);

  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack laterWriteBack;
  world->writeBack(laterWriteBack);
  const auto *later = findBody(laterWriteBack, "box-body");
  ASSERT_NE(later, nullptr);
  EXPECT_NEAR(later->worldTransform.position().y(), settledY, 1e-4f);
}

TEST(PhantomBulletWorldTest, ThinCardCcdStopsAtGround) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.1f, 0.0f});
  snapshot.bodies[0].linearVelocity = {0.0f, -25.0f, 0.0f};
  snapshot.bodies[0].continuousCollision = true;
  addGround(snapshot);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *card = findBody(writeBack, "box-body");
  ASSERT_NE(card, nullptr);
  EXPECT_GT(card->worldTransform.position().y(), -0.01f);
}

TEST(PhantomBulletWorldTest, UsesCommonExponentialDampingRate) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.world.substeps = 12;
  snapshot.bodies[0].linearVelocity = {10.0f, 0.0f, 0.0f};
  snapshot.bodies[0].linearDamping = 0.7f;

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->linearVelocity.x(), 10.0f * std::exp(-0.7f), 0.02f);
}

TEST(PhantomBulletWorldTest, HonorsWorldAxisLocks) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.bodies[0].linearVelocity = {2.0f, 2.0f, 0.0f};
  snapshot.bodies[0].angularVelocity = {0.0f, 0.0f, 2.0f};
  snapshot.bodies[0].lockFlags =
      phPhysicsLockBit(PhPhysicsLockFlag::PositionX) |
      phPhysicsLockBit(PhPhysicsLockFlag::RotationZ);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(0.25);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->worldTransform.position().x(), 0.0f, 1e-5f);
  EXPECT_GT(body->worldTransform.position().y(), 2.1f);
  EXPECT_NEAR(body->angularVelocity.z(), 0.0f, 1e-5f);
}

TEST(PhantomBulletWorldTest, PreservesBodyOriginWithExplicitMassFrame) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  auto &body = snapshot.bodies[0];
  body.centerOfMass = {0.2f, 0.0f, 0.0f};
  body.inertiaDiagonal = {0.1f, 0.12f, 0.14f};
  body.inertiaRotation =
      PhQuaternionf(PhVector3f::UnitZ(), 0.25f * std::numbers::pi_v<float>);
  body.angularVelocity = {0.0f, 2.0f, 0.0f};
  const PhVector3f initialCenter =
      body.worldTransform.position() +
      body.worldTransform.rotation() * body.centerOfMass;

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *result = findBody(writeBack, "box-body");
  ASSERT_NE(result, nullptr);
  const PhVector3f center =
      result->worldTransform.position() +
      result->worldTransform.rotation() * body.centerOfMass;
  EXPECT_NEAR((center - initialCenter).norm(), 0.0f, 1e-3f);
  EXPECT_GT((result->worldTransform.position() - body.worldTransform.position())
                .norm(),
            0.01f);
}

TEST(PhantomBulletWorldTest, HonorsMutualLayerMasks) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.colliders[0].layer = 2;
  snapshot.colliders[0].mask = 2;
  addGround(snapshot);
  snapshot.colliders[1].layer = 1;
  snapshot.colliders[1].mask = 1;

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 90; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_LT(body->worldTransform.position().y(), -1.0f);
}
