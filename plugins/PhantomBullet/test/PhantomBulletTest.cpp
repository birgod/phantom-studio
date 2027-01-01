#include <PhEngine.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhProvided.hpp>
#include <physics/PhPhysicsProvider.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include <plugin/PhPlugin.hpp>
#include "PhBulletProvider.hpp"
#include "PhTestProviders.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <memory>
#include <numbers>
#include <string>
#include <utility>
#include <vector>

#include <BulletSoftBody/btSoftBodyHelpers.h>
#include <BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h>
#include <BulletSoftBody/btSoftRigidDynamicsWorld.h>
#include <btBulletDynamicsCommon.h>
#include <gtest/gtest.h>

// The plugin as the plugin server makes it, through the module's entry points.
// Its header defines them (PH_REGISTER_PLUGIN), and the plugin's sources are
// compiled into this test, so including the header here would define them
// twice.
PH_PLUGIN_EXPORT PhPlugin *createPlugin();
PH_PLUGIN_EXPORT void destroyPlugin(PhPlugin *plugin);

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

PhVector3f deformableCenter(const PhPhysicsDeformableWriteBack &deformable) {
  PhVector3f center = PhVector3f::Zero();
  for (const auto &vertex : deformable.worldVertices)
    center += vertex;
  return center / static_cast<float>(deformable.worldVertices.size());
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

PhPhysicsSceneSnapshot makeDeformableBasketSnapshot() {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "deformable-basket";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  snapshot.world.substeps = 1;

  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  material.friction = 0.8f;
  snapshot.materials.push_back(material);
  addGround(snapshot);

  PhCollisionShapeDesc sphere;
  sphere.shapeId = "ball-shape";
  sphere.type = PhCollisionShapeType::Sphere;
  sphere.radius = 0.1f;
  snapshot.shapes.push_back(sphere);

  PhPhysicsColliderDesc ballCollider;
  ballCollider.colliderId = "ball-collider";
  ballCollider.nodeId = "ball-node";
  ballCollider.bodyId = "ball";
  ballCollider.shapeId = sphere.shapeId;
  ballCollider.materialId = material.materialId;
  snapshot.colliders.push_back(ballCollider);

  PhPhysicsBodyDesc ball;
  ball.bodyId = "ball";
  ball.nodeId = "ball-node";
  ball.motion = PhPhysicsBodyMotion::Dynamic;
  ball.worldTransform.setPosition({0.0f, 0.9f, 0.0f});
  ball.mass = 0.03f;
  ball.continuousCollision = true;
  snapshot.bodies.push_back(ball);

  constexpr int grid = 7;
  constexpr float spacing = 0.1f;
  PhPhysicsDeformableDesc basket;
  basket.deformableId = "basket";
  basket.nodeId = "basket-node";
  basket.dimension = 2;
  basket.mass = 0.25f;
  basket.radius = 0.02f;
  basket.friction = {0.8f, 0.0f, 0.0f};
  basket.equality = PhPhysicsDeformableEquality::Edge;
  basket.edgeDamping = 0.2f;
  basket.young = 2.0e5f;
  basket.poisson = 0.2f;
  basket.thickness = 0.01f;
  basket.elastic2d = PhPhysicsDeformableElastic2d::Bend;
  for (int z = 0; z < grid; ++z) {
    for (int x = 0; x < grid; ++x) {
      const float px = (x - 0.5f * (grid - 1)) * spacing;
      const float pz = (z - 0.5f * (grid - 1)) * spacing;
      const float wall =
          std::max(0.0f, std::max(std::abs(px), std::abs(pz)) - 1.5f * spacing);
      basket.vertices.emplace_back(px, 0.12f + 2.0f * wall, pz);
    }
  }
  for (int z = 0; z + 1 < grid; ++z) {
    for (int x = 0; x + 1 < grid; ++x) {
      const uint32_t a = static_cast<uint32_t>(z * grid + x);
      const uint32_t b = a + 1;
      const uint32_t c = a + grid;
      const uint32_t d = c + 1;
      basket.elements.insert(basket.elements.end(), {a, c, b, b, c, d});
    }
  }
  snapshot.deformables.push_back(std::move(basket));
  return snapshot;
}

std::shared_ptr<PhMesh3d> makeBoxHullMesh(const PhVector3f &halfExtents) {
  std::array<PhMesh3d::Vertex, 8> vertices{};
  size_t index = 0;
  for (float x : {-halfExtents.x(), halfExtents.x()})
    for (float y : {-halfExtents.y(), halfExtents.y()})
      for (float z : {-halfExtents.z(), halfExtents.z()})
        vertices[index++].position = {x, y, z};
  auto mesh = std::make_shared<PhMesh3d>();
  mesh->setVertexData(
      PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                  sizeof(vertices)),
      static_cast<uint32_t>(vertices.size()));
  return mesh;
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
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Actuators));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::Deformables));
  EXPECT_TRUE(capabilities.supports(PhPhysicsFeature::SurfaceVelocity));
  EXPECT_NE(provider.createWorld({}), nullptr);
}

TEST(PhantomBulletWorldTest, DeformableBasketCatchesARigidBallAndWritesBack) {
  PhBulletProvider provider;
  const auto snapshot = makeDeformableBasketSnapshot();
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 750; ++i)
    world->step(0.002);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  ASSERT_EQ(writeBack.deformables.size(), 1u);
  const auto &basket = writeBack.deformables.front();
  EXPECT_EQ(basket.deformableId, "basket");
  ASSERT_EQ(basket.worldVertices.size(),
            snapshot.deformables.front().vertices.size());
  for (const auto &vertex : basket.worldVertices)
    EXPECT_TRUE(std::isfinite(vertex.x()) && std::isfinite(vertex.y()) &&
                std::isfinite(vertex.z()));

  const auto *ball = findBody(writeBack, "ball");
  ASSERT_NE(ball, nullptr);
  const auto &ballPosition = ball->worldTransform.position();
  EXPECT_TRUE(std::isfinite(ballPosition.x()) &&
              std::isfinite(ballPosition.y()) &&
              std::isfinite(ballPosition.z()));
  EXPECT_GT(ballPosition.y(), 0.12f)
      << "the rigid ball fell through the deformable pocket";
  EXPECT_LT(ballPosition.y(), 0.6f)
      << "the rigid ball did not settle into the pocket";
  EXPECT_LT(std::hypot(ballPosition.x(), ballPosition.z()), 0.35f);

  float maximumDisplacement = 0.0f;
  for (size_t i = 0; i < basket.worldVertices.size(); ++i)
    maximumDisplacement =
        std::max(maximumDisplacement, (basket.worldVertices[i] -
                                       snapshot.deformables.front().vertices[i])
                                          .norm());
  EXPECT_GT(maximumDisplacement, 0.01f);
}

TEST(PhantomBulletWorldTest,
     LightClothDoesNotPushAHeavySphereByTheFullPenetration) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "cloth-heavy-sphere";
  snapshot.world.gravity.setZero();

  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  material.friction = 0.5f;
  snapshot.materials.push_back(material);

  PhCollisionShapeDesc shape;
  shape.shapeId = "sphere-shape";
  shape.type = PhCollisionShapeType::Sphere;
  shape.radius = 0.1f;
  snapshot.shapes.push_back(shape);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "sphere-collider";
  collider.nodeId = "sphere-node";
  collider.bodyId = "sphere";
  collider.shapeId = shape.shapeId;
  collider.materialId = material.materialId;
  snapshot.colliders.push_back(collider);

  PhPhysicsBodyDesc sphere;
  sphere.bodyId = "sphere";
  sphere.nodeId = "sphere-node";
  sphere.motion = PhPhysicsBodyMotion::Dynamic;
  sphere.mass = 40.0f;
  snapshot.bodies.push_back(sphere);

  PhPhysicsDeformableDesc cloth;
  cloth.deformableId = "cloth";
  cloth.nodeId = "cloth-node";
  cloth.dimension = 2;
  cloth.mass = 1.0f;
  cloth.radius = 0.01f;
  cloth.equality = PhPhysicsDeformableEquality::Edge;
  cloth.vertices = {
      {-0.2f, 0.09f, -0.2f},
      {0.2f, 0.09f, -0.2f},
      {-0.2f, 0.09f, 0.2f},
      {0.2f, 0.09f, 0.2f},
  };
  cloth.elements = {0, 2, 1, 1, 2, 3};
  snapshot.deformables.push_back(cloth);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, sphere.bodyId);
  ASSERT_NE(body, nullptr);
  EXPECT_GT(body->worldTransform.position().y(), -0.002f)
      << "the positional correction must follow inverse mass instead of "
         "moving the heavy rigid body by the cloth's full penetration";
  ASSERT_EQ(writeBack.deformables.size(), 1u);
  EXPECT_GT(deformableCenter(writeBack.deformables[0]).y(), 0.09f);
}

TEST(PhantomBulletWorldTest,
     DeformableInternalDampingDoesNotSlowCenterOfMassFall) {
  auto snapshot = makeDeformableBasketSnapshot();
  snapshot.bodies.clear();
  snapshot.colliders.clear();
  snapshot.shapes.clear();
  snapshot.materials.clear();
  snapshot.deformables[0].edgeDamping = 1.0f;

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  PhPhysicsWriteBack initial;
  world->writeBack(initial);
  ASSERT_EQ(initial.deformables.size(), 1u);
  ASSERT_FALSE(initial.deformables[0].worldVertices.empty());
  const PhVector3f initialCenter = deformableCenter(initial.deformables[0]);

  constexpr int frameCount = 12;
  constexpr double frameTime = 1.0 / 60.0;
  for (int i = 0; i < frameCount; ++i)
    world->step(frameTime);

  PhPhysicsWriteBack moved;
  world->writeBack(moved);
  ASSERT_EQ(moved.deformables.size(), 1u);
  const PhVector3f movedCenter = deformableCenter(moved.deformables[0]);
  constexpr double elapsed = frameCount * frameTime;
  const float expectedY =
      initialCenter.y() +
      0.5f * snapshot.world.gravity.y() * static_cast<float>(elapsed * elapsed);
  EXPECT_NEAR(movedCenter.x(), initialCenter.x(), 1e-4f);
  EXPECT_NEAR(movedCenter.y(), expectedY, 0.01f);
  EXPECT_NEAR(movedCenter.z(), initialCenter.z(), 1e-4f);
}

// The plugin adds its backend as its own, and it goes with the plugin: the
// plugin server takes it away before the plugin's finalize().
TEST(PhantomBulletPluginTest, AddsItsBackendWhichGoesWithIt) {
  auto &providers = PhTestProviders::server();
  const std::unique_ptr<PhPlugin, void (*)(PhPlugin *)> plugin(createPlugin(),
                                                               destroyPlugin);
  ASSERT_NE(plugin, nullptr);
  {
    PhProvided::Scope scope("Bullet");
    EXPECT_TRUE(plugin->initialize());
  }
  EXPECT_NE(providers.find<PhPhysicsProvider>("bullet"), nullptr);
  EXPECT_EQ(providers.getOwner("physics", "bullet"), "Bullet");

  providers.removeAllOf("Bullet");
  plugin->finalize();
  EXPECT_EQ(providers.find<PhPhysicsProvider>("bullet"), nullptr);

  PhEngine::instance().finalize();
}

// A hand takes a body, moves it and throws it (PhPointerDragComponent3d):
// kinematic and where its node is for as long, then dynamic again with the
// speed it is given.
TEST(PhantomBulletWorldTest, ABodyTakenByTheHandIsThrownWhenLetGo) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity = {0.0f, 0.0f, 0.0f};
  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  auto &body = snapshot.bodies[0];
  const auto where = [&] {
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    const auto *found = findBody(writeBack, body.bodyId);
    EXPECT_NE(found, nullptr);
    return found ? found->worldTransform.position() : PhVector3f();
  };
  body.motion = PhPhysicsBodyMotion::Kinematic;
  for (int i = 1; i <= 10; ++i) {
    body.worldTransform.setPosition({0.1f * static_cast<float>(i), 2.0f, 0.0f});
    world->syncFromScene(snapshot);
    world->step(1.0 / 60.0);
  }
  EXPECT_NEAR(where().x(), 1.0f, 0.02f);

  body.motion = PhPhysicsBodyMotion::Dynamic;
  body.linearVelocity = {0.0f, 3.0f, 0.0f};
  for (int i = 0; i < 30; ++i) {
    world->syncFromScene(snapshot);
    world->step(1.0 / 60.0);
  }
  EXPECT_NEAR(where().x(), 1.0f, 0.02f);
  EXPECT_NEAR(where().y(), 3.5f, 0.05f);
}

// A Wrench actuator pushes its body as the body's own frame says, turned as
// the body is: the push forward of a body turned a quarter about up is along
// x. Unread, a body asked to move by a wrench stayed where it was.
TEST(PhantomBulletWorldTest, AWrenchPushesTheBodyInItsOwnFrame) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity = {0.0f, 0.0f, 0.0f};
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(Eigen::Quaternionf(Eigen::AngleAxisf(
          std::numbers::pi_v<float> / 2.0f, Eigen::Vector3f::UnitY()))));
  PhPhysicsActuatorDesc wrench;
  wrench.actuatorId = "push";
  wrench.target = PhPhysicsActuatorTarget::Wrench;
  wrench.targetId = "box-body";
  wrench.type = PhPhysicsActuatorType::Motor;
  wrench.control = 2.0f;
  wrench.forceGear = {0.0f, 0.0f, 1.0f};
  snapshot.actuators.push_back(wrench);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->syncFromScene(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  // 2 N on 1 kg for a second.
  EXPECT_NEAR(body->linearVelocity.x(), 2.0f, 0.05f);
  EXPECT_NEAR(body->linearVelocity.z(), 0.0f, 0.05f);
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

TEST(PhantomBulletWorldTest, ZeroMarginDoesNotInflateSmallConvexHulls) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.gravity.setZero();

  constexpr float halfExtent = 0.0095f;
  constexpr float clearance = 0.0002f;
  PhCollisionShapeDesc shape;
  shape.shapeId = "cubelet";
  shape.type = PhCollisionShapeType::ConvexHull;
  shape.mesh = makeBoxHullMesh(PhVector3f(halfExtent, halfExtent, halfExtent));
  snapshot.shapes.push_back(shape);

  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  material.restitution = 0.0f;
  snapshot.materials.push_back(material);

  for (int i = 0; i < 2; ++i) {
    const std::string suffix = std::to_string(i);
    PhPhysicsBodyDesc body;
    body.bodyId = "body-" + suffix;
    body.nodeId = "node-" + suffix;
    body.motion = PhPhysicsBodyMotion::Dynamic;
    body.mass = 0.00253704f;
    body.worldTransform.setPosition(
        {i * (2.0f * halfExtent + clearance), 0.0f, 0.0f});
    snapshot.bodies.push_back(body);

    PhPhysicsColliderDesc collider;
    collider.colliderId = "collider-" + suffix;
    collider.nodeId = body.nodeId;
    collider.bodyId = body.bodyId;
    collider.shapeId = shape.shapeId;
    collider.materialId = material.materialId;
    collider.contactMargin = 0.0f;
    snapshot.colliders.push_back(collider);
  }

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  ASSERT_EQ(writeBack.bodies.size(), 2u);
  for (const auto &body : writeBack.bodies) {
    EXPECT_NEAR(body.linearVelocity.norm(), 0.0f, 1e-6f);
    EXPECT_NEAR(body.angularVelocity.norm(), 0.0f, 1e-6f);
  }
  EXPECT_TRUE(world->drainContactEvents().empty());
}

namespace {
// A box that falls far off from all else, turning.
void addOther(PhPhysicsSceneSnapshot &snapshot) {
  PhCollisionShapeDesc shape = snapshot.shapes[0];
  shape.shapeId = "other-box";
  snapshot.shapes.push_back(shape);
  PhPhysicsColliderDesc collider = snapshot.colliders[0];
  collider.colliderId = "other-collider";
  collider.nodeId = "other-node";
  collider.bodyId = "other";
  collider.shapeId = shape.shapeId;
  snapshot.colliders.push_back(collider);
  PhPhysicsBodyDesc body = snapshot.bodies[0];
  body.bodyId = "other";
  body.nodeId = "other-node";
  body.worldTransform.setPosition({20.0f, 60.0f, 0.0f});
  body.angularVelocity = {0.5f, 0.0f, 0.2f};
  snapshot.bodies.push_back(body);
}

// The first body, a box, in another size, as the scene tells of it.
void resize(PhPhysicsSceneSnapshot &snapshot, const PhVector3f &half) {
  snapshot.shapes[0].halfExtents = half;
  snapshot.shapes[0].shapeId =
      "box@" + std::to_string(half.x()) + "," + std::to_string(half.y());
  snapshot.colliders[0].shapeId = snapshot.shapes[0].shapeId;
}

float heightOf(PhPhysicsWorld &world, const std::string &bodyId) {
  PhPhysicsWriteBack back;
  world.writeBack(back);
  const auto *body = findBody(back, bodyId);
  return body ? body->worldTransform.position().y() : -1000.0f;
}
} // namespace

// A body that grows has another shape from then on, and nothing else is built
// anew for it: the snapshot says where all of them started, and whatever was
// would be back there. Nor is it when a joint holds the one that grows.
TEST(PhantomBulletWorldTest, ABodyThatGrowsLeavesTheOthersAsTheyAre) {
  for (const bool isHeld : {false, true}) {
    SCOPED_TRACE(isHeld);
    PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
    addGround(snapshot);
    addOther(snapshot);
    // Nor by one whose shape there is nothing to make of.
    PhCollisionShapeDesc empty;
    empty.shapeId = "empty";
    empty.type = PhCollisionShapeType::ConvexHull;
    snapshot.shapes.push_back(empty);
    PhPhysicsColliderDesc collider = snapshot.colliders[0];
    collider.colliderId = "empty-collider";
    collider.bodyId = "empty-body";
    collider.shapeId = empty.shapeId;
    snapshot.colliders.push_back(collider);
    PhPhysicsBodyDesc body;
    body.bodyId = "empty-body";
    body.motion = PhPhysicsBodyMotion::Static;
    snapshot.bodies.push_back(body);
    if (isHeld) {
      PhPhysicsJointDesc joint;
      joint.jointId = "joint";
      joint.bodyId = "box-body";
      joint.connectedBodyId = "ground-body";
      joint.type = PhPhysicsJointType::Fixed;
      snapshot.joints.push_back(joint);
    }
    PhBulletProvider provider;
    const auto run = [&](bool grows) {
      PhPhysicsSceneSnapshot told = snapshot;
      auto world = provider.createWorld(told.world);
      world->rebuild(told);
      std::vector<float> own, others;
      for (int i = 0; i < 180; ++i) {
        if (grows && i >= 60 && i < 120) {
          const float half = 0.5f + 0.5f * static_cast<float>(i - 59) / 60.0f;
          resize(told, {half, half, half});
          world->syncFromScene(told);
        }
        world->step(1.0 / 60.0);
        own.push_back(heightOf(*world, "box-body"));
        others.push_back(heightOf(*world, "other"));
      }
      return std::pair(own, others);
    };
    const auto [still, stillOthers] = run(false);
    const auto [grown, grownOthers] = run(true);
    EXPECT_NEAR(still.back(), isHeld ? 2.0f : 0.5f, 0.02f);
    EXPECT_NEAR(grown[59], isHeld ? 2.0f : 0.5f, 0.02f);
    EXPECT_NEAR(grown.back(), isHeld ? 2.0f : 1.0f, 0.02f);
    EXPECT_LT(stillOthers.back(), 20.0f);
    for (size_t i = 0; i < stillOthers.size(); ++i)
      ASSERT_NEAR(stillOthers[i], grownOthers[i], 1e-3f) << i;
  }
}

// It falls and turns as one that was that large from the beginning.
TEST(PhantomBulletWorldTest, AnotherShapeIsAsHeavyToTurn) {
  PhPhysicsSceneSnapshot small = makeFallingBoxSnapshot();
  addGround(small);
  small.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f(0.6f, 0.0f, 0.8f), 0.5f));
  PhPhysicsSceneSnapshot large = small;
  large.shapes[0].halfExtents = {0.4f, 1.0f, 0.2f};
  PhBulletProvider provider;
  auto changed = provider.createWorld(small.world);
  changed->rebuild(small);
  changed->syncFromScene(large);
  auto made = provider.createWorld(large.world);
  made->rebuild(large);
  for (int i = 0; i < 60; ++i) {
    changed->step(1.0 / 60.0);
    made->step(1.0 / 60.0);
  }
  PhPhysicsWriteBack one, two;
  changed->writeBack(one);
  made->writeBack(two);
  const PhTransformf &a = findBody(one, "box-body")->worldTransform;
  const PhTransformf &b = findBody(two, "box-body")->worldTransform;
  EXPECT_LT((a.position() - b.position()).norm(), 1e-3f);
  EXPECT_GT(std::abs(a.rotation().toEigen().dot(b.rotation().toEigen())),
            0.99999f);
  // It has turned over by then: a wrong inertia would show.
  EXPECT_LT(std::abs(a.rotation().toEigen().dot(
                small.bodies[0].worldTransform.rotation().toEigen())),
            0.999f);
}

// What has come to rest on a thing comes down when that gets lower.
TEST(PhantomBulletWorldTest, WhatRestsOnABodyThatShrinksComesDown) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  addOther(snapshot);
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.0f, 0.0f});
  snapshot.bodies[1].worldTransform.setPosition({0.0f, 1.05f, 0.0f});
  snapshot.bodies[1].angularVelocity = {0.0f, 0.0f, 0.0f};
  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  // Long enough to fall asleep.
  for (int i = 0; i < 300; ++i)
    world->step(1.0 / 60.0);
  EXPECT_NEAR(heightOf(*world, "other"), 1.0f, 0.02f);
  resize(snapshot, {0.5f, 0.2f, 0.5f});
  world->syncFromScene(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);
  EXPECT_NEAR(heightOf(*world, "other"), 0.7f, 0.02f);
}

// A cloth stays on what grows under it, whether the plugin has them meet or
// Bullet.
TEST(PhantomBulletWorldTest, AClothStaysOnWhatGrowsUnderIt) {
  for (const auto type :
       {PhCollisionShapeType::Box, PhCollisionShapeType::ConvexHull}) {
    SCOPED_TRACE(static_cast<int>(type));
    PhPhysicsSceneSnapshot snapshot = makeDeformableBasketSnapshot();
    snapshot.bodies.erase(snapshot.bodies.begin() + 1);
    snapshot.colliders.erase(snapshot.colliders.begin() + 1);
    PhCollisionShapeDesc &shape = snapshot.shapes[1];
    const auto setHeight = [&](float half) {
      shape.shapeId = "table@" + std::to_string(half);
      shape.type = type;
      shape.halfExtents = {0.2f, half, 0.2f};
      shape.mesh = type == PhCollisionShapeType::ConvexHull
                       ? makeBoxHullMesh(shape.halfExtents)
                       : nullptr;
      snapshot.colliders.back().shapeId = shape.shapeId;
    };
    PhPhysicsColliderDesc collider = snapshot.colliders[0];
    collider.colliderId = "table-collider";
    collider.bodyId = "table";
    snapshot.colliders.push_back(collider);
    PhPhysicsBodyDesc table = snapshot.bodies[0];
    table.bodyId = "table";
    table.nodeId = "table-node";
    snapshot.bodies.push_back(table);
    setHeight(0.2f);
    for (PhVector3f &vertex : snapshot.deformables[0].vertices)
      vertex.y() = 0.25f;
    PhBulletProvider provider;
    auto world = provider.createWorld(snapshot.world);
    world->rebuild(snapshot);
    const auto middle = [&] {
      PhPhysicsWriteBack back;
      world->writeBack(back);
      return back.deformables[0].worldVertices[24].y();
    };
    for (int i = 0; i < 120; ++i)
      world->step(1.0 / 60.0);
    // It is 2 cm thick to either side.
    EXPECT_NEAR(middle(), 0.22f, 0.01f);
    for (int i = 1; i <= 60; ++i) {
      setHeight(0.2f + 0.2f * static_cast<float>(i) / 60.0f);
      world->syncFromScene(snapshot);
      world->step(1.0 / 60.0);
    }
    for (int i = 0; i < 60; ++i)
      world->step(1.0 / 60.0);
    EXPECT_NEAR(middle(), 0.42f, 0.02f);
    for (int i = 0; i < 300; ++i)
      world->step(1.0 / 60.0);
    EXPECT_NEAR(middle(), 0.42f, 0.02f) << "nor does it sink in";
  }
}

// Bullet's order of the links, which the plugin asks for, makes a cloth no
// other: only what does not touch the same vertices changes places.
TEST(PhantomBulletWorldTest, TheOrderOfItsLinksDoesNotChangeACloth) {
  constexpr int kSide = 12;
  const auto fall = [](bool isOrdered) {
    btSoftBodyRigidBodyCollisionConfiguration configuration;
    btCollisionDispatcher dispatcher(&configuration);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    btSoftRigidDynamicsWorld world(&dispatcher, &broadphase, &solver,
                                   &configuration);
    std::unique_ptr<btSoftBody> cloth(btSoftBodyHelpers::CreatePatch(
        world.getWorldInfo(), {-1, 0, -1}, {1, 0, -1}, {-1, 0, 1}, {1, 0, 1},
        kSide, kSide, 1 + 2, true));
    cloth->m_cfg.piterations = 20;
    const auto links = [&] {
      std::vector<std::pair<ptrdiff_t, ptrdiff_t>> all;
      for (int i = 0; i < cloth->m_links.size(); ++i)
        all.emplace_back(cloth->m_links[i].m_n[0] - &cloth->m_nodes[0],
                         cloth->m_links[i].m_n[1] - &cloth->m_nodes[0]);
      return all;
    };
    if (isOrdered) {
      const auto before = links();
      btSoftBodyHelpers::ReoptimizeLinkOrder(cloth.get());
      EXPECT_NE(links(), before);
    }
    world.addSoftBody(cloth.get());
    for (int i = 0; i < 120; ++i)
      world.stepSimulation(btScalar(1) / 240, 0);
    std::vector<std::array<float, 3>> vertices;
    for (int i = 0; i < cloth->m_nodes.size(); ++i) {
      const btVector3 &at = cloth->m_nodes[i].m_x;
      vertices.push_back({at.x(), at.y(), at.z()});
    }
    world.removeSoftBody(cloth.get());
    return vertices;
  };
  const auto plain = fall(false);
  EXPECT_LT(plain[kSide * kSide / 2][1], -0.1f);
  EXPECT_EQ(fall(true), plain);
}

TEST(PhantomBulletWorldTest, BallJointDampingSettlesRelativeRotation) {
  auto makeSnapshot = [](float damping) {
    auto snapshot = makeFallingBoxSnapshot();
    snapshot.world.gravity.setZero();
    snapshot.bodies[0].worldTransform.setPosition({});
    snapshot.bodies[0].angularVelocity = {1.0f, 2.0f, 3.0f};

    PhPhysicsBodyDesc mount;
    mount.bodyId = "mount";
    mount.nodeId = "mount";
    mount.motion = PhPhysicsBodyMotion::Static;
    snapshot.bodies.push_back(mount);

    PhPhysicsJointDesc joint;
    joint.jointId = "ball";
    joint.bodyId = "box-body";
    joint.connectedBodyId = "mount";
    joint.type = PhPhysicsJointType::Ball;
    joint.damping = damping;
    snapshot.joints.push_back(joint);
    return snapshot;
  };

  PhBulletProvider provider;
  auto finalSpeed = [&](float damping) {
    auto snapshot = makeSnapshot(damping);
    auto world = provider.createWorld(snapshot.world);
    world->rebuild(snapshot);
    for (int i = 0; i < 60; ++i)
      world->step(1.0 / 60.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    const auto *body = findBody(writeBack, "box-body");
    EXPECT_NE(body, nullptr);
    return body ? body->angularVelocity.norm() : 0.0f;
  };

  EXPECT_GT(finalSpeed(0.0f), 3.0f);
  EXPECT_LT(finalSpeed(1.0f), 0.05f);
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

// Tendon velocity is measured at its attachment, not at the center of mass.
// Otherwise an off-center point rotating away from the anchor looks stationary
// to the solver, and the delayed correction injects energy on the next step.
TEST(PhantomBulletWorldTest, TendonCancelsSeparatingAttachmentVelocity) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.bodies[0].worldTransform.setPosition({1.0f, 0.0f, 0.0f});
  snapshot.bodies[0].angularVelocity = {0.0f, 0.0f, -2.0f};

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(anchor);

  const PhVector3f localAttachment{0.0f, 0.5f, 0.0f};
  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "off-center";
  tendon.maxLength = std::sqrt(1.25f);
  tendon.attachments = {
      {"anchor", {}},
      {"box-body", localAttachment},
  };
  snapshot.tendons.push_back(tendon);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  world->step(1.0 / 120.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  const PhVector3f relativePoint =
      body->worldTransform.rotation() * localAttachment;
  const PhVector3f attachmentPoint =
      body->worldTransform.position() + relativePoint;
  const PhVector3f attachmentVelocity =
      body->linearVelocity + body->angularVelocity.cross(relativePoint);
  const float separatingSpeed =
      attachmentVelocity.dot(attachmentPoint.normalized());
  EXPECT_LT(separatingSpeed, 0.05f)
      << "the attachment is still moving outward and will stretch the tendon";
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

TEST(PhantomBulletWorldTest, ExcludedBodiesPassEachOther) {
  auto snapshot = makeFallingBoxSnapshot();
  addGround(snapshot);
  // Stated on either of them.
  snapshot.bodies[1].collisionExclusions = {snapshot.bodies[0].bodyId};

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

namespace {
// A serial two-link arm: link "a" hinges to a distant static anchor, link "b"
// hinges to "a" (offset in z so the boxes never touch). A joint coupling gears
// the second joint to the first: j_b = ratio * j_a.
PhPhysicsSceneSnapshot makeCoupledChain(float ratio) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  snapshot.materials.push_back(material);

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 5.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "c_anchor";
  anchorCollider.nodeId = "anchor";
  anchorCollider.bodyId = "anchor";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "material";
  snapshot.colliders.push_back(anchorCollider);

  auto addLink = [&](const char *id, const PhVector3f &pos,
                     const char *parent) {
    PhPhysicsBodyDesc body;
    body.bodyId = id;
    body.nodeId = id;
    body.motion = PhPhysicsBodyMotion::Dynamic;
    body.worldTransform.setPosition(pos);
    body.mass = 1.0f;
    snapshot.bodies.push_back(body);

    PhPhysicsColliderDesc collider;
    collider.colliderId = std::string("c_") + id;
    collider.nodeId = id;
    collider.bodyId = id;
    collider.shapeId = "box";
    collider.materialId = "material";
    snapshot.colliders.push_back(collider);

    PhPhysicsJointDesc joint;
    joint.jointId = std::string("j_") + id;
    joint.bodyId = id;
    joint.connectedBodyId = parent;
    joint.type = PhPhysicsJointType::Hinge;
    joint.anchor = {-0.2f, 0.0f, 0.0f};
    joint.axis = {0.0f, 0.0f, 1.0f};
    snapshot.joints.push_back(joint);
  };
  addLink("a", {0.2f, 2.0f, 0.0f}, "anchor");
  addLink("b", {0.6f, 2.0f, 0.5f}, "a");

  PhPhysicsJointCouplingDesc coupling;
  coupling.couplingId = "couple";
  coupling.jointId1 = "j_b"; // dependent
  coupling.jointId2 = "j_a"; // driver
  coupling.polycoef = {{0.0f, ratio, 0.0f, 0.0f, 0.0f}};
  snapshot.jointCouplings.push_back(coupling);
  return snapshot;
}

float rotationAngle(const PhQuaternionf &q) {
  return 2.0f * std::acos(std::min(std::abs(q.w()), 1.0f));
}
} // namespace

// A joint-coupling equality gears two hinges in a chain together: gravity
// swings the driver joint and the dependent joint tracks it by the coupling
// ratio.
TEST(PhantomBulletWorldTest, JointCouplingGearsTwoHinges) {
  PhPhysicsSceneSnapshot snapshot = makeCoupledChain(0.5f);
  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 55; ++i)
    world->step(1.0 / 240.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *a = findBody(wb, "a");
  const auto *b = findBody(wb, "b");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  const float jointA = rotationAngle(a->worldTransform.rotation());
  const float jointB = rotationAngle(a->worldTransform.rotation().conjugate() *
                                     b->worldTransform.rotation());
  ASSERT_GT(jointA, 0.05f) << "the driver joint did not swing";
  ASSERT_LT(jointA, 1.4f) << "swing too large to measure faithfully";
  EXPECT_NEAR(jointB, 0.5f * jointA, 0.3f * jointA + 0.03f);
}

// A position servo on one side of a joint equality also holds the coupled side
// at its authored coordinate. Velocity-only coupling allows a small error on
// the first step to accumulate into a permanently folded arm.
TEST(PhantomBulletWorldTest, JointCouplingCorrectsPositionDrift) {
  PhPhysicsSceneSnapshot snapshot = makeCoupledChain(-0.5f);
  PhPhysicsActuatorDesc actuator;
  actuator.actuatorId = "servo";
  actuator.target = PhPhysicsActuatorTarget::Joint;
  actuator.targetId = "j_b";
  actuator.type = PhPhysicsActuatorType::Position;
  actuator.gain = 10.0f;
  snapshot.actuators.push_back(actuator);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *a = findBody(writeBack, "a");
  const auto *b = findBody(writeBack, "b");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_LT(rotationAngle(a->worldTransform.rotation()), 0.1f);
  EXPECT_LT(rotationAngle(a->worldTransform.rotation().conjugate() *
                          b->worldTransform.rotation()),
            0.1f);
}

// Adhesion pulls a body toward what it touches: a box driven with adhesion to
// the floor resists an upward kick that would otherwise launch it.
TEST(PhantomBulletWorldTest, AdhesionHoldsABodyToTheFloor) {
  auto build = [](bool adhere) {
    PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
    addGround(snapshot);
    snapshot.bodies[0].mass = 1.0f;
    snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.5f, 0.0f});
    snapshot.bodies[0].linearVelocity = {0.0f, 3.0f, 0.0f};
    if (adhere) {
      PhPhysicsActuatorDesc act;
      act.actuatorId = "stick";
      act.target = PhPhysicsActuatorTarget::Body;
      act.targetId = "box-body";
      act.gain = 500.0f;
      act.ctrlMin = 0.0f;
      act.ctrlMax = 1.0f;
      act.control = 1.0f;
      snapshot.actuators.push_back(act);
    }
    return snapshot;
  };

  PhBulletProvider provider;
  auto runPeak = [&](bool adhere) {
    auto snapshot = build(adhere);
    auto world = provider.createWorld(snapshot.world);
    world->rebuild(snapshot);
    float peak = 0.5f;
    for (int i = 0; i < 60; ++i) {
      world->step(1.0 / 120.0);
      PhPhysicsWriteBack wb;
      world->writeBack(wb);
      const auto *b = findBody(wb, "box-body");
      if (b)
        peak = std::max(peak, b->worldTransform.position().y());
    }
    return peak;
  };

  const float freePeak = runPeak(false);
  const float heldPeak = runPeak(true);
  EXPECT_GT(freePeak, 0.7f) << "the free box should launch";
  EXPECT_LT(heldPeak, freePeak - 0.1f) << "adhesion should hold it down";
}

// A Position-target joint actuator servos a hinge to hold a target angle
// against gravity, instead of letting the joint go slack and fall free.
TEST(PhantomBulletWorldTest, JointActuatorHoldsHingeAtPositionTarget) {
  PhPhysicsSceneSnapshot snapshot;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  snapshot.materials.push_back(material);

  // Kept far from the arm so the static anchor box cannot collide with it
  // (the hinge pivot is derived from the arm's frame, not the anchor's).
  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 5.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "c_anchor";
  anchorCollider.nodeId = "anchor";
  anchorCollider.bodyId = "anchor";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "material";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsBodyDesc arm;
  arm.bodyId = "arm";
  arm.nodeId = "arm";
  arm.motion = PhPhysicsBodyMotion::Dynamic;
  arm.worldTransform.setPosition({0.5f, 0.0f, 0.0f});
  arm.mass = 1.0f;
  snapshot.bodies.push_back(arm);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "c_arm";
  collider.nodeId = "arm";
  collider.bodyId = "arm";
  collider.shapeId = "box";
  collider.materialId = "material";
  snapshot.colliders.push_back(collider);

  PhPhysicsJointDesc joint;
  joint.jointId = "j_arm";
  joint.bodyId = "arm";
  joint.connectedBodyId = "anchor";
  joint.type = PhPhysicsJointType::Hinge;
  joint.anchor = {-0.5f, 0.0f, 0.0f}; // pivot at the arm's near end
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhPhysicsActuatorDesc act;
  act.actuatorId = "servo";
  act.target = PhPhysicsActuatorTarget::Joint;
  act.targetId = "j_arm";
  act.type = PhPhysicsActuatorType::Position;
  act.gain = 200.0f;  // stiff enough to resist gravity on a light arm
  act.control = 0.0f; // hold level
  snapshot.actuators.push_back(act);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *armWb = findBody(wb, "arm");
  ASSERT_NE(armWb, nullptr);
  const float angle = rotationAngle(armWb->worldTransform.rotation());
  EXPECT_LT(angle, 0.15f) << "the servo should hold the arm near level";
}

// A hinge's reference directions must come from one shared world frame. When
// the child has a rotated explicit mass frame, deriving the parent and child
// reference directions independently makes target angle zero look non-zero and
// the servo immediately folds an otherwise stationary arm.
TEST(PhantomBulletWorldTest, PositionActuatorRespectsRotatedMassFrame) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  auto &arm = snapshot.bodies[0];
  arm.worldTransform.setPosition({0.0f, 0.0f, 0.0f});
  arm.centerOfMass = {0.05f, 0.0f, 0.0f};
  arm.inertiaDiagonal = {0.1f, 0.12f, 0.14f};
  arm.inertiaRotation =
      PhQuaternionf(PhVector3f::UnitX(), 0.25f * std::numbers::pi_v<float>);

  PhPhysicsBodyDesc mount;
  mount.bodyId = "mount";
  mount.nodeId = "mount";
  mount.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(mount);

  PhPhysicsJointDesc joint;
  joint.jointId = "hinge";
  joint.bodyId = "box-body";
  joint.connectedBodyId = "mount";
  joint.type = PhPhysicsJointType::Hinge;
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhPhysicsActuatorDesc actuator;
  actuator.actuatorId = "servo";
  actuator.target = PhPhysicsActuatorTarget::Joint;
  actuator.targetId = "hinge";
  actuator.type = PhPhysicsActuatorType::Position;
  actuator.gain = 10.0f;
  snapshot.actuators.push_back(actuator);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *result = findBody(writeBack, "box-body");
  ASSERT_NE(result, nullptr);
  EXPECT_LT(rotationAngle(result->worldTransform.rotation()), 0.03f);
}

// A Velocity-target joint actuator spins a hinge toward a target angular
// speed rather than leaving it undriven.
TEST(PhantomBulletWorldTest, JointActuatorDrivesHingeAtVelocityTarget) {
  PhPhysicsSceneSnapshot snapshot;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  snapshot.materials.push_back(material);

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 5.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "c_anchor";
  anchorCollider.nodeId = "anchor";
  anchorCollider.bodyId = "anchor";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "material";
  snapshot.colliders.push_back(anchorCollider);

  PhPhysicsBodyDesc arm;
  arm.bodyId = "arm";
  arm.nodeId = "arm";
  arm.motion = PhPhysicsBodyMotion::Dynamic;
  arm.worldTransform.setPosition({0.5f, 0.0f, 0.0f});
  arm.mass = 1.0f;
  snapshot.bodies.push_back(arm);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "c_arm";
  collider.nodeId = "arm";
  collider.bodyId = "arm";
  collider.shapeId = "box";
  collider.materialId = "material";
  snapshot.colliders.push_back(collider);

  PhPhysicsJointDesc joint;
  joint.jointId = "j_arm";
  joint.bodyId = "arm";
  joint.connectedBodyId = "anchor";
  joint.type = PhPhysicsJointType::Hinge;
  joint.anchor = {-0.5f, 0.0f, 0.0f};
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhPhysicsActuatorDesc act;
  act.actuatorId = "spin";
  act.target = PhPhysicsActuatorTarget::Joint;
  act.targetId = "j_arm";
  act.type = PhPhysicsActuatorType::Velocity;
  act.gain = 200.0f;  // torque limit, high enough to reach the target speed
  act.control = 1.0f; // target angular velocity, rad/s
  snapshot.actuators.push_back(act);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *armWb = findBody(wb, "arm");
  ASSERT_NE(armWb, nullptr);
  EXPECT_NEAR(armWb->angularVelocity.z(), 1.0f, 0.3f)
      << "the joint should spin up toward the target angular velocity";
}

// A static body with no collider geometry (MJCF's implicit worldbody, or any
// body kept purely as a mount) must still exist so a joint can anchor to it.
// Regression: it was being skipped, which silently dropped every joint hanging
// off it and let the whole mechanism free-fall.
TEST(PhantomBulletWorldTest, ColliderlessMountBodyStillAnchorsAJoint) {
  PhPhysicsSceneSnapshot snapshot;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  snapshot.materials.push_back(material);

  // Static mount with NO collider -- the case that used to be skipped.
  PhPhysicsBodyDesc mount;
  mount.bodyId = "mount";
  mount.nodeId = "mount";
  mount.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(mount);

  PhPhysicsBodyDesc arm;
  arm.bodyId = "arm";
  arm.nodeId = "arm";
  arm.motion = PhPhysicsBodyMotion::Dynamic;
  arm.worldTransform.setPosition({0.5f, 0.0f, 0.0f});
  arm.mass = 1.0f;
  snapshot.bodies.push_back(arm);

  PhPhysicsColliderDesc collider;
  collider.colliderId = "c_arm";
  collider.nodeId = "arm";
  collider.bodyId = "arm";
  collider.shapeId = "box";
  collider.materialId = "material";
  snapshot.colliders.push_back(collider);

  PhPhysicsJointDesc joint;
  joint.jointId = "j_arm";
  joint.bodyId = "arm";
  joint.connectedBodyId = "mount"; // hinge anchored to the colliderless body
  joint.type = PhPhysicsJointType::Hinge;
  joint.anchor = {-0.5f, 0.0f, 0.0f};
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *armWb = findBody(wb, "arm");
  ASSERT_NE(armWb, nullptr);
  // Held by the hinge, the arm swings down about the pivot but its pivot end
  // stays put -- it must not free-fall away as it did when the mount vanished.
  EXPECT_GT(armWb->worldTransform.position().y(), -1.0f)
      << "the arm free-fell -- its mount body was dropped";
}

// Pulley branches contribute geometric length / divisor to the common tendon
// length. The raw path is longer than maxLength here, but its weighted length
// is shorter, so a correct solver must not yank the endpoint toward the pulley.
TEST(PhantomBulletWorldTest, PulleyDivisorDoesNotShortenTheRoutedTendon) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.bodies[0].mass = 1.0f;
  snapshot.bodies[0].worldTransform.setPosition({0.4f, -0.9f, 0.0f});

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(anchor);

  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "pulley";
  tendon.maxLength = 0.8f;
  tendon.attachments = {
      {"anchor", {0.0f, 0.0f, 0.0f}, 0.0f},
      {"anchor", {0.4f, 0.0f, 0.0f}, 0.0f},
      {"anchor", {0.4f, 0.0f, 0.0f}, 3.0f},
      {"box-body", {0.0f, 0.0f, 0.0f}, 0.0f},
  };
  snapshot.tendons.push_back(tendon);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_LT(body->linearVelocity.norm(), 0.01f);
  EXPECT_NEAR(body->worldTransform.position().y(), -0.9f, 0.001f);
}

// A pulley tendon must import and simulate on Bullet without diverging.
TEST(PhantomBulletWorldTest, PulleyTendonStaysBounded) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].mass = 1.0f;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 2.0f, 0.0f});

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 3.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsTendonDesc tendon;
  tendon.tendonId = "pulley";
  tendon.minLength = 0.0f;
  tendon.maxLength = 1.0f;
  tendon.attachments = {
      {"anchor", {0.0f, 0.0f, 0.0f}, 0.0f},
      {"anchor", {0.2f, 0.0f, 0.0f}, 0.0f},
      {"anchor", {0.2f, 0.0f, 0.0f}, 2.0f}, // pulley: new branch, divisor 2
      {"box-body", {0.0f, 0.5f, 0.0f}, 0.0f},
  };
  snapshot.tendons.push_back(tendon);

  PhBulletProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *body = findBody(wb, "box-body");
  ASSERT_NE(body, nullptr);
  EXPECT_FALSE(std::isnan(body->worldTransform.position().y()));
  EXPECT_LT(body->worldTransform.position().norm(), 20.0f);
}
