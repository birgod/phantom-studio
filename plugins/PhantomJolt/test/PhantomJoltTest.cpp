#include <core/PhMesh3d.hpp>
#include <physics/PhPhysicsWorld.hpp>
#include "PhJoltProvider.hpp"

#include <array>
#include <cmath>
#include <memory>
#include <numbers>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <gtest/gtest.h>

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
  collider.materialId = "mat";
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
  material.materialId = "mat";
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
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::FluidDrag));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::AxisLocks));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Sleeping));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::MaterialCombine));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::AerodynamicLift));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Actuators));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Deformables));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::SurfaceVelocity));

  auto world = provider.createWorld({});
  ASSERT_NE(world, nullptr);
}

TEST(PhantomJoltWorldTest, DeformableBasketCatchesARigidBallAndWritesBack) {
  PhJoltProvider provider;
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
  EXPECT_GT(ball->worldTransform.position().y(), 0.12f)
      << "the rigid ball fell through the deformable pocket";
  EXPECT_LT(ball->worldTransform.position().y(), 0.6f)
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

namespace {

// Uneven by a millimetre, so that it can leave its plane.
PhPhysicsSceneSnapshot makeClothSnapshot(uint32_t points) {
  constexpr float kSide = 2.0f;
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "cloth";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
  snapshot.materials.push_back(material);
  auto &cloth = snapshot.deformables.emplace_back();
  cloth.deformableId = cloth.nodeId = "cloth";
  cloth.dimension = 2;
  cloth.mass = 1.0f;
  cloth.radius = 0.01f;
  cloth.equality = PhPhysicsDeformableEquality::Edge;
  const auto at = [&](uint32_t i) {
    return kSide *
           (static_cast<float>(i) / static_cast<float>(points - 1) - 0.5f);
  };
  for (uint32_t z = 0; z < points; ++z)
    for (uint32_t x = 0; x < points; ++x)
      cloth.vertices.emplace_back(
          at(x), 0.001f * static_cast<float>((x * 7 + z * 13) % 10) / 10.0f,
          at(z));
  for (uint32_t z = 0; z + 1 < points; ++z)
    for (uint32_t x = 0; x + 1 < points; ++x) {
      const uint32_t a = z * points + x;
      cloth.elements.insert(cloth.elements.end(), {a, a + points, a + 1, a + 1,
                                                   a + points, a + points + 1});
    }
  return snapshot;
}

// How much of it is spread out: 1 is flat.
float spreadOf(const std::vector<PhVector3f> &vertices,
               const std::vector<uint32_t> &elements) {
  PhVector3f sum = PhVector3f::Zero();
  float area = 0.0f;
  for (size_t i = 0; i + 2 < elements.size(); i += 3) {
    const PhVector3f &a = vertices[elements[i]];
    const PhVector3f face =
        (vertices[elements[i + 1]] - a).cross(vertices[elements[i + 2]] - a);
    sum += face;
    area += face.norm();
  }
  return sum.norm() / area;
}

std::vector<PhVector3f> simulated(const PhPhysicsSceneSnapshot &snapshot,
                                  float seconds) {
  PhJoltProvider provider;
  const auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < static_cast<int>(seconds * 60.0f); ++i) {
    world->syncFromScene(snapshot);
    world->step(1.0 / 60.0);
  }
  PhPhysicsWriteBack out;
  world->writeBack(out);
  EXPECT_EQ(out.deformables.size(), 1u);
  return out.deformables.empty() ? std::vector<PhVector3f>()
                                 : out.deformables.front().worldVertices;
}

} // namespace

// Nothing pulls at one part of it more than at another.
TEST(PhantomJoltWorldTest, AClothThatFallsFreelyStaysFlat) {
  const auto snapshot = makeClothSnapshot(40);
  EXPECT_GT(spreadOf(simulated(snapshot, 1.5f),
                     snapshot.deformables.front().elements),
            0.99f);
}

TEST(PhantomJoltWorldTest, TheWindCarriesAClothAlongWithoutFoldingIt) {
  auto snapshot = makeClothSnapshot(24);
  snapshot.world.gravity.setZero();
  snapshot.world.fluidDensity = 1.2f;
  snapshot.world.fluidVelocity = {0.0f, 5.0f, 0.0f};
  const auto vertices = simulated(snapshot, 1.5f);
  EXPECT_GT(spreadOf(vertices, snapshot.deformables.front().elements), 0.98f);
  EXPECT_GT(vertices.front().y(), 3.0f) << "it was not carried";
}

// Laid over a table it hangs down at the sides, and does not come off.
TEST(PhantomJoltWorldTest, AClothStaysOnATable) {
  auto snapshot = makeClothSnapshot(40);
  addGround(snapshot);
  PhCollisionShapeDesc top;
  top.shapeId = "table";
  top.type = PhCollisionShapeType::Box;
  top.halfExtents = {0.6f, 0.6f, 0.6f};
  snapshot.shapes.push_back(top);
  PhPhysicsColliderDesc collider;
  collider.colliderId = "table-collider";
  collider.nodeId = "table-node";
  collider.bodyId = "table-body";
  collider.shapeId = top.shapeId;
  collider.materialId = "mat";
  snapshot.colliders.push_back(collider);
  PhPhysicsBodyDesc body;
  body.bodyId = collider.bodyId;
  body.nodeId = collider.nodeId;
  body.motion = PhPhysicsBodyMotion::Static;
  body.worldTransform.setPosition({0.0f, 0.6f, 0.0f});
  snapshot.bodies.push_back(body);
  auto &cloth = snapshot.deformables.front();
  cloth.worldTransform.setPosition({0.0f, 1.4f, 0.0f});
  const auto vertices = simulated(snapshot, 2.0f);
  ASSERT_EQ(vertices.size(), 1600u);
  EXPECT_NEAR(vertices[20 * 40 + 20].y(), 1.21f, 0.03f);
  EXPECT_GT(spreadOf(vertices, cloth.elements), 0.35f);
  for (const PhVector3f &vertex : vertices)
    EXPECT_GT(vertex.y(), 0.3f) << "on the floor";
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

// A hand takes a body, moves it and throws it (PhPointerDragComponent3d):
// kinematic and where its node is for as long, then dynamic again with the
// speed it is given.
TEST(PhantomJoltWorldTest, ABodyTakenByTheHandIsThrownWhenLetGo) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity = {0.0f, 0.0f, 0.0f};
  PhJoltProvider provider;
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
TEST(PhantomJoltWorldTest, AWrenchPushesTheBodyInItsOwnFrame) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity = {0.0f, 0.0f, 0.0f};
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(Eigen::Quaternionf(Eigen::AngleAxisf(
          std::numbers::pi_v<float> / 2.0f, Eigen::Vector3f::UnitY()))));
  PhPhysicsActuatorDesc wrench;
  wrench.actuatorId = "push";
  wrench.target = PhPhysicsActuatorTarget::Wrench;
  wrench.targetId = "body";
  wrench.type = PhPhysicsActuatorType::Motor;
  wrench.control = 2.0f;
  wrench.forceGear = {0.0f, 0.0f, 1.0f};
  snapshot.actuators.push_back(wrench);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->syncFromScene(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  // 2 N on 1 kg for a second.
  EXPECT_NEAR(body->linearVelocity.x(), 2.0f, 0.05f);
  EXPECT_NEAR(body->linearVelocity.z(), 0.0f, 0.05f);
}

TEST(PhantomJoltWorldTest, SyncsKinematicTransform) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Kinematic;
  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);

  snapshot.bodies[0].worldTransform.setPosition({3.0f, 4.0f, 5.0f});
  world->syncFromScene(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_TRUE(
      body->worldTransform.position().isApprox({3.0f, 4.0f, 5.0f}, 1.0e-4f));
}

TEST(PhantomJoltWorldTest, HonorsWorldAxisLocks) {
  PhJoltProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.bodies[0].linearVelocity = {2.0f, 2.0f, 0.0f};
  snapshot.bodies[0].angularVelocity = {0.0f, 0.0f, 2.0f};
  snapshot.bodies[0].lockFlags =
      phPhysicsLockBit(PhPhysicsLockFlag::PositionX) |
      phPhysicsLockBit(PhPhysicsLockFlag::RotationZ);
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(0.25);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->worldTransform.position().x(), 0.0f, 1e-5f);
  EXPECT_GT(body->worldTransform.position().y(), 2.1f);
  EXPECT_NEAR(body->angularVelocity.z(), 0.0f, 1e-5f);
}

TEST(PhantomJoltWorldTest, ContinuousCollisionStopsAFastThinBody) {
  PhJoltProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.shapes[0].halfExtents = {0.05f, 0.002f, 0.03f};
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.1f, 0.0f});
  snapshot.bodies[0].linearVelocity = {0.0f, -25.0f, 0.0f};
  snapshot.bodies[0].continuousCollision = true;
  addGround(snapshot);
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_GT(body->worldTransform.position().y(), -0.01f);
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

// A body that grows has another shape from then on, and nothing else is built
// anew for it: the snapshot says where all of them started, and whatever was
// would be back there.
TEST(PhantomJoltWorldTest, ABodyThatGrowsLeavesTheOthersAsTheyAre) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  addGround(snapshot);
  PhPhysicsColliderDesc collider = snapshot.colliders[0];
  collider.colliderId = "other-collider";
  collider.nodeId = "other-node";
  collider.bodyId = "other";
  collider.shapeId = "other-box";
  snapshot.colliders.push_back(collider);
  PhCollisionShapeDesc shape = snapshot.shapes[0];
  shape.shapeId = "other-box";
  snapshot.shapes.push_back(shape);
  PhPhysicsBodyDesc other = snapshot.bodies[0];
  other.bodyId = "other";
  other.nodeId = "other-node";
  other.worldTransform.setPosition({20.0f, 60.0f, 0.0f});
  other.angularVelocity = {0.5f, 0.0f, 0.2f};
  snapshot.bodies.push_back(other);

  PhJoltProvider provider;
  const auto run = [&](bool grows) {
    PhPhysicsSceneSnapshot told = snapshot;
    auto world = provider.createWorld(told.world);
    world->rebuild(told);
    std::vector<float> heights;
    for (int i = 0; i < 180; ++i) {
      if (grows && i >= 60 && i < 120) {
        const float half = 0.5f + 0.5f * static_cast<float>(i - 59) / 60.0f;
        told.shapes[0].halfExtents = {half, half, half};
        told.shapes[0].shapeId = "box@" + std::to_string(half);
        told.colliders[0].shapeId = told.shapes[0].shapeId;
        world->syncFromScene(told);
      }
      world->step(1.0 / 60.0);
      PhPhysicsWriteBack back;
      world->writeBack(back);
      if (i == 59 || i == 179)
        heights.push_back(
            findBody(back, "body")->worldTransform.position().y());
      heights.push_back(findBody(back, "other")->worldTransform.position().y());
    }
    return heights;
  };
  const std::vector<float> still = run(false);
  const std::vector<float> grown = run(true);
  ASSERT_EQ(still.size(), grown.size());
  EXPECT_NEAR(grown[59], 0.5f, 0.02f);
  EXPECT_NEAR(still[still.size() - 2], 0.5f, 0.02f);
  EXPECT_NEAR(grown[grown.size() - 2], 1.0f, 0.02f);
  for (size_t i = 0; i < still.size(); ++i)
    if (i != still.size() - 2)
      ASSERT_NEAR(still[i], grown[i], 1e-3f) << i;
}

// It falls and turns as one that was that large from the beginning.
TEST(PhantomJoltWorldTest, AnotherShapeIsAsHeavyToTurn) {
  PhPhysicsSceneSnapshot small = makeFallingBoxSnapshot();
  addGround(small);
  small.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f(0.6f, 0.0f, 0.8f), 0.5f));
  PhPhysicsSceneSnapshot large = small;
  large.shapes[0].halfExtents = {0.4f, 1.0f, 0.2f};
  PhJoltProvider provider;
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
  const PhTransformf &a = findBody(one, "body")->worldTransform;
  const PhTransformf &b = findBody(two, "body")->worldTransform;
  EXPECT_LT((a.position() - b.position()).norm(), 1e-3f);
  EXPECT_GT(std::abs(a.rotation().toEigen().dot(b.rotation().toEigen())),
            0.99999f);
  // It has turned over by then: a wrong inertia would show.
  EXPECT_LT(std::abs(a.rotation().toEigen().dot(
                small.bodies[0].worldTransform.rotation().toEigen())),
            0.999f);
}

// A joint holds a body by where it was built: that world is built anew.
TEST(PhantomJoltWorldTest, ABodyOnAJointGrowsWithIt) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  addGround(snapshot);
  PhPhysicsJointDesc joint;
  joint.jointId = "joint";
  joint.bodyId = "body";
  joint.connectedBodyId = "ground-body";
  joint.type = PhPhysicsJointType::Fixed;
  joint.anchor = {0.0f, 0.0f, 0.0f};
  snapshot.joints.push_back(joint);
  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int round = 0; round < 2; ++round) {
    for (int i = 0; i < 30; ++i)
      world->step(1.0 / 60.0);
    PhPhysicsWriteBack back;
    world->writeBack(back);
    EXPECT_NEAR(findBody(back, "body")->worldTransform.position().y(), 2.0f,
                0.02f)
        << round;
    snapshot.shapes[0].halfExtents = {0.5f, 1.0f, 0.5f};
    world->syncFromScene(snapshot);
  }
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

namespace {
PhPhysicsSceneSnapshot makeDragOnlyBalloonsSnapshot(bool includeRamp) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "drag-only-balloons";
  snapshot.world.gravity = {0.0f, -9.81f, 0.0f};
  snapshot.world.fluidDensity = 1.204f;
  snapshot.world.fluidViscosity = 1.8e-5f;

  PhPhysicsMaterialDesc material;
  material.materialId = "material";
  material.friction = 0.2f;
  snapshot.materials.push_back(material);

  PhCollisionShapeDesc groundShape;
  groundShape.shapeId = "ground";
  groundShape.type = PhCollisionShapeType::Plane;
  snapshot.shapes.push_back(groundShape);

  PhPhysicsBodyDesc ground;
  ground.bodyId = "ground";
  ground.nodeId = "ground";
  ground.motion = PhPhysicsBodyMotion::Static;
  ground.worldTransform.setPosition({0.0f, -0.5f, 0.0f});
  snapshot.bodies.push_back(ground);

  PhPhysicsColliderDesc groundCollider;
  groundCollider.colliderId = "ground-collider";
  groundCollider.nodeId = ground.nodeId;
  groundCollider.bodyId = ground.bodyId;
  groundCollider.shapeId = groundShape.shapeId;
  groundCollider.materialId = material.materialId;
  snapshot.colliders.push_back(groundCollider);

  if (includeRamp) {
    PhCollisionShapeDesc rampShape;
    rampShape.shapeId = "ramp";
    rampShape.type = PhCollisionShapeType::Box;
    rampShape.halfExtents = {0.4f, 0.03f, 0.2f};
    snapshot.shapes.push_back(rampShape);

    PhPhysicsBodyDesc ramp;
    ramp.bodyId = "ramp";
    ramp.nodeId = "ramp";
    ramp.motion = PhPhysicsBodyMotion::Static;
    ramp.worldTransform.setPosition({0.0f, -0.4f, 0.0f});
    ramp.worldTransform.setRotation(PhQuaternionf(
        PhVector3f::UnitZ(), -20.0f * std::numbers::pi_v<float> / 180.0f));
    snapshot.bodies.push_back(ramp);

    PhPhysicsColliderDesc rampCollider;
    rampCollider.colliderId = "ramp-collider";
    rampCollider.nodeId = ramp.nodeId;
    rampCollider.bodyId = ramp.bodyId;
    rampCollider.shapeId = rampShape.shapeId;
    rampCollider.materialId = material.materialId;
    snapshot.colliders.push_back(rampCollider);
  }

  PhCollisionShapeDesc weightShape;
  weightShape.shapeId = "weight-shape";
  weightShape.type = PhCollisionShapeType::Box;
  weightShape.halfExtents = {0.015f, 0.015f, 0.015f};
  snapshot.shapes.push_back(weightShape);

  PhPhysicsBodyDesc weight;
  weight.bodyId = "weight";
  weight.nodeId = "weight";
  weight.motion = PhPhysicsBodyMotion::Dynamic;
  weight.mass = 0.0347f;
  weight.worldTransform.setPosition({0.3f, 0.2f, 0.0f});
  snapshot.bodies.push_back(weight);

  PhPhysicsColliderDesc weightCollider;
  weightCollider.colliderId = "weight-collider";
  weightCollider.nodeId = weight.nodeId;
  weightCollider.bodyId = weight.bodyId;
  weightCollider.shapeId = weightShape.shapeId;
  weightCollider.materialId = material.materialId;
  snapshot.colliders.push_back(weightCollider);

  PhCollisionShapeDesc balloonShape;
  balloonShape.shapeId = "balloon-shape";
  balloonShape.type = PhCollisionShapeType::Ellipsoid;
  balloonShape.halfExtents = {0.12f, 0.15f, 0.12f};
  snapshot.shapes.push_back(balloonShape);

  struct Balloon {
    const char *id;
    PhVector3f position;
    PhVector3f weightAnchor;
    float maxLength;
  };
  constexpr float balloonMass = 0.005522773f / 4.0f;
  const std::array balloons{
      Balloon{"pink", {-0.2f, 0.2f, -0.1f}, {0.013f, 0.013f, -0.013f}, 0.6f},
      Balloon{"blue", {0.1f, 0.2f, -0.1f}, {0.013f, 0.013f, -0.013f}, 0.4f},
      Balloon{"green", {0.1f, 0.2f, 0.1f}, {-0.013f, 0.013f, 0.013f}, 0.3f},
      Balloon{"orange", {-0.12f, 0.2f, 0.12f}, {-0.013f, 0.013f, 0.013f}, 0.5f},
  };
  for (const auto &balloon : balloons) {
    PhPhysicsBodyDesc body;
    body.bodyId = balloon.id;
    body.nodeId = balloon.id;
    body.motion = PhPhysicsBodyMotion::Dynamic;
    body.mass = balloonMass;
    body.gravityScale = -6.2f;
    body.fluidModel = PhPhysicsFluidModel::Aerodynamic;
    body.buoyancyScale = 0.0f;
    body.worldTransform.setPosition(balloon.position);
    snapshot.bodies.push_back(body);

    PhPhysicsColliderDesc collider;
    collider.colliderId = std::string(balloon.id) + "-collider";
    collider.nodeId = balloon.id;
    collider.bodyId = balloon.id;
    collider.shapeId = balloonShape.shapeId;
    collider.materialId = material.materialId;
    snapshot.colliders.push_back(collider);

    PhPhysicsTendonDesc tendon;
    tendon.tendonId = std::string(balloon.id) + "-tendon";
    tendon.maxLength = balloon.maxLength;
    tendon.attachments = {
        {balloon.id, {0.0f, -0.17f, 0.0f}},
        {"weight", balloon.weightAnchor},
    };
    snapshot.tendons.push_back(tendon);
  }
  return snapshot;
}
} // namespace

// Imported MJCF balloons carry their authored buoyancy through a negative
// gravity scale, while fluidshape contributes drag only. A zero buoyancyScale
// must therefore not keep waking the tendon island: doing so accumulates tiny
// distance-constraint corrections until a slightly heavier weight rises.
TEST(PhantomJoltWorldTest, DragOnlyBalloonsLetAHeavierWeightStayDown) {
  const auto snapshot = makeDragOnlyBalloonsSnapshot(false);
  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 1200; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack settled;
  world->writeBack(settled);
  const auto *settledWeight = findBody(settled, "weight");
  ASSERT_NE(settledWeight, nullptr);

  for (int i = 0; i < 2400; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack final;
  world->writeBack(final);
  const auto *finalWeight = findBody(final, "weight");
  ASSERT_NE(finalWeight, nullptr);
  EXPECT_LT(finalWeight->worldTransform.position().y(),
            settledWeight->worldTransform.position().y() + 0.02f)
      << "settled=" << settledWeight->worldTransform.position().y()
      << " final=" << finalWeight->worldTransform.position().y();
  EXPECT_LT(finalWeight->linearVelocity.norm(), 0.02f);
}

// The same near-balanced system must keep moving after the weight strikes the
// ramp. An aggressive island sleep turns that brief slowdown into an abrupt,
// adhesion-like stop even though the combined sliding friction is only 0.04.
TEST(PhantomJoltWorldTest, DragOnlyBalloonsKeepWeightSlidingAfterRampImpact) {
  const auto snapshot = makeDragOnlyBalloonsSnapshot(true);
  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack afterImpact;
  world->writeBack(afterImpact);
  const auto *impactWeight = findBody(afterImpact, "weight");
  ASSERT_NE(impactWeight, nullptr);

  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack later;
  world->writeBack(later);
  const auto *movingWeight = findBody(later, "weight");
  ASSERT_NE(movingWeight, nullptr);
  EXPECT_LT(movingWeight->worldTransform.position().x(),
            impactWeight->worldTransform.position().x() - 0.06f);
  EXPECT_GT(movingWeight->linearVelocity.norm(), 0.03f);
}

TEST(PhantomJoltWorldTest, OverlappingThinCardsDoNotGainKineticEnergy) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.materials[0].friction = 0.1f;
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

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *first = findBody(writeBack, "body");
  const auto *second = findBody(writeBack, "second-body");
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_LT(first->linearVelocity.norm(), 0.01f);
  EXPECT_LT(second->linearVelocity.norm(), 0.01f);
}

TEST(PhantomJoltWorldTest, AirDragSlowsAThinCard) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 10.0f, 0.0f});

  PhJoltProvider provider;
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

  const auto *vacuum = findBody(vacuumWriteBack, "body");
  const auto *air = findBody(airWriteBack, "body");
  ASSERT_NE(vacuum, nullptr);
  ASSERT_NE(air, nullptr);
  EXPECT_GT(air->worldTransform.position().y(),
            vacuum->worldTransform.position().y() + 1.0f);
  EXPECT_LT(std::abs(air->linearVelocity.y()),
            std::abs(vacuum->linearVelocity.y()));
}

TEST(PhantomJoltWorldTest, AerodynamicMagnusLiftDeflectsAThinCard) {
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

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(0.2);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *result = findBody(writeBack, "body");
  ASSERT_NE(result, nullptr);
  EXPECT_LT(result->worldTransform.position().z(), -0.002f);
}

TEST(PhantomJoltWorldTest, TiltedThinCardFallsFlatInsteadOfSleepingOnEdge) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.055f, 0.0f});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 1.553343f));
  addGround(snapshot);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 600; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *card = findBody(writeBack, "body");
  ASSERT_NE(card, nullptr);
  const PhVector3f broadFaceNormal =
      card->worldTransform.rotation() * PhVector3f::UnitY();
  EXPECT_GT(std::abs(broadFaceNormal.y()), 0.995f);
  EXPECT_LT(card->linearVelocity.norm(), 0.01f);
  EXPECT_LT(card->angularVelocity.norm(), 0.05f);
}

TEST(PhantomJoltWorldTest, ThinCardSlidesOffALowFrictionObstacle) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;

  PhPhysicsMaterialDesc obstacleMaterial;
  obstacleMaterial.materialId = "obstacle-material";
  obstacleMaterial.friction = 0.6f;
  snapshot.materials.push_back(obstacleMaterial);

  PhCollisionShapeDesc obstacleShape;
  obstacleShape.shapeId = "obstacle-shape";
  obstacleShape.type = PhCollisionShapeType::Box;
  obstacleShape.halfExtents = {1.0f, 0.05f, 0.5f};
  snapshot.shapes.push_back(obstacleShape);

  PhPhysicsColliderDesc obstacleCollider;
  obstacleCollider.colliderId = "obstacle-collider";
  obstacleCollider.nodeId = "obstacle-node";
  obstacleCollider.bodyId = "obstacle-body";
  obstacleCollider.shapeId = obstacleShape.shapeId;
  obstacleCollider.materialId = obstacleMaterial.materialId;
  snapshot.colliders.push_back(obstacleCollider);

  constexpr float slope = 0.174532925f;
  const PhQuaternionf rotation(PhVector3f::UnitZ(), slope);
  PhPhysicsBodyDesc obstacleBody;
  obstacleBody.bodyId = "obstacle-body";
  obstacleBody.nodeId = "obstacle-node";
  obstacleBody.motion = PhPhysicsBodyMotion::Static;
  obstacleBody.worldTransform.setRotation(rotation);
  snapshot.bodies.push_back(obstacleBody);

  const PhVector3f initialPosition = rotation * PhVector3f{0.4f, 0.052f, 0.0f};
  snapshot.bodies[0].worldTransform.setPosition(initialPosition);
  snapshot.bodies[0].worldTransform.setRotation(rotation);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 180; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *card = findBody(writeBack, "body");
  ASSERT_NE(card, nullptr);
  const PhVector3f downhill = rotation * -PhVector3f::UnitX();
  const float travel =
      (card->worldTransform.position() - initialPosition).dot(downhill);
  EXPECT_GT(travel, 0.2f);
}

TEST(PhantomJoltWorldTest, ThinCardsDoNotCollectOnARoundedObstacle) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;

  PhPhysicsMaterialDesc obstacleMaterial;
  obstacleMaterial.materialId = "obstacle-material";
  obstacleMaterial.friction = 0.6f;
  snapshot.materials.push_back(obstacleMaterial);

  PhCollisionShapeDesc obstacleShape;
  obstacleShape.shapeId = "obstacle-shape";
  obstacleShape.type = PhCollisionShapeType::Capsule;
  obstacleShape.radius = 0.03f;
  obstacleShape.height = 0.2f;
  snapshot.shapes.push_back(obstacleShape);

  PhPhysicsColliderDesc obstacleCollider;
  obstacleCollider.colliderId = "obstacle-collider";
  obstacleCollider.nodeId = "obstacle-node";
  obstacleCollider.bodyId = "obstacle-body";
  obstacleCollider.shapeId = obstacleShape.shapeId;
  obstacleCollider.materialId = obstacleMaterial.materialId;
  snapshot.colliders.push_back(obstacleCollider);

  PhPhysicsBodyDesc obstacleBody;
  obstacleBody.bodyId = "obstacle-body";
  obstacleBody.nodeId = "obstacle-node";
  obstacleBody.motion = PhPhysicsBodyMotion::Static;
  obstacleBody.worldTransform.setPosition({0.0f, 0.03f, 0.0f});
  obstacleBody.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.5f * std::numbers::pi_v<float>));
  snapshot.bodies.push_back(obstacleBody);
  addGround(snapshot);

  constexpr std::array<float, 3> offsets{-0.022f, 0.016f, 0.026f};
  constexpr std::array<float, 3> tilts{0.12f, -0.18f, 0.22f};
  snapshot.bodies[0].worldTransform.setPosition({-0.05f, 0.14f, offsets[0]});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitX(), tilts[0]));
  for (int i = 1; i < 3; ++i) {
    auto body = snapshot.bodies[0];
    body.bodyId = "card-" + std::to_string(i);
    body.nodeId = body.bodyId + "-node";
    body.worldTransform.setPosition(
        {-0.05f + 0.05f * i, 0.14f + 0.015f * i, offsets[i]});
    body.worldTransform.setRotation(
        PhQuaternionf(PhVector3f::UnitX(), tilts[i]));
    snapshot.bodies.push_back(body);

    auto collider = snapshot.colliders[0];
    collider.colliderId = body.bodyId + "-collider";
    collider.nodeId = body.nodeId;
    collider.bodyId = body.bodyId;
    snapshot.colliders.push_back(collider);
  }

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 360; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  int cardsAboveObstacle = 0;
  for (const auto &body : writeBack.bodies)
    if (body.bodyId != obstacleBody.bodyId &&
        body.worldTransform.position().y() > 0.04f)
      ++cardsAboveObstacle;
  EXPECT_EQ(cardsAboveObstacle, 0);
}

TEST(PhantomJoltWorldTest, OverlappingThinCardsSettleHorizontally) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({-0.015f, 0.045f, 0.0f});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.44f));

  auto secondBody = snapshot.bodies[0];
  secondBody.bodyId = "second-body";
  secondBody.nodeId = "second-node";
  secondBody.worldTransform.setPosition({0.02f, 0.065f, 0.008f});
  secondBody.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), -0.38f));
  snapshot.bodies.push_back(secondBody);
  auto secondCollider = snapshot.colliders[0];
  secondCollider.bodyId = secondBody.bodyId;
  secondCollider.nodeId = secondBody.nodeId;
  secondCollider.colliderId = "second-collider";
  snapshot.colliders.push_back(secondCollider);
  addGround(snapshot);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 600; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *first = findBody(writeBack, "body");
  const auto *second = findBody(writeBack, secondBody.bodyId);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  const PhVector3f firstNormal =
      first->worldTransform.rotation() * PhVector3f::UnitY();
  const PhVector3f secondNormal =
      second->worldTransform.rotation() * PhVector3f::UnitY();
  EXPECT_GT(std::abs(firstNormal.y()), 0.995f);
  EXPECT_GT(std::abs(secondNormal.y()), 0.995f);
}

TEST(PhantomJoltWorldTest, AngledThinCardTurnsInsteadOfBouncingOffTheGround) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.04f, 0.0f});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.35f));
  addGround(snapshot);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  bool impacted = false;
  float maximumAngularSpeed = 0.0f;
  float maximumUpwardSpeed = 0.0f;
  for (int i = 0; i < 120; ++i) {
    world->step(1.0 / 240.0);
    if (!world->drainContactEvents().empty())
      impacted = true;
    if (!impacted)
      continue;
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    const auto *card = findBody(writeBack, "body");
    ASSERT_NE(card, nullptr);
    maximumAngularSpeed =
        std::max(maximumAngularSpeed, card->angularVelocity.norm());
    maximumUpwardSpeed = std::max(maximumUpwardSpeed, card->linearVelocity.y());
  }

  EXPECT_TRUE(impacted);
  EXPECT_GT(maximumAngularSpeed, 1.5f);
  EXPECT_LT(maximumUpwardSpeed, 0.05f);
}

TEST(PhantomJoltWorldTest, CollidingCardsDoNotSleepBelowAnAirborneObstacle) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({-0.025f, 1.2f, 0.012f});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.22f));

  auto secondBody = snapshot.bodies[0];
  secondBody.bodyId = "second-body";
  secondBody.nodeId = "second-node";
  secondBody.worldTransform.setPosition({0.015f, 1.34f, -0.01f});
  secondBody.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), -0.18f));
  snapshot.bodies.push_back(secondBody);
  auto secondCollider = snapshot.colliders[0];
  secondCollider.bodyId = secondBody.bodyId;
  secondCollider.nodeId = secondBody.nodeId;
  secondCollider.colliderId = "second-collider";
  snapshot.colliders.push_back(secondCollider);

  PhCollisionShapeDesc obstacleShape;
  obstacleShape.shapeId = "obstacle-shape";
  obstacleShape.type = PhCollisionShapeType::Capsule;
  obstacleShape.radius = 0.03f;
  obstacleShape.height = 0.2f;
  snapshot.shapes.push_back(obstacleShape);
  PhPhysicsColliderDesc obstacleCollider;
  obstacleCollider.colliderId = "obstacle-collider";
  obstacleCollider.nodeId = "obstacle-node";
  obstacleCollider.bodyId = "obstacle-body";
  obstacleCollider.shapeId = obstacleShape.shapeId;
  obstacleCollider.materialId = "mat";
  snapshot.colliders.push_back(obstacleCollider);
  PhPhysicsBodyDesc obstacleBody;
  obstacleBody.bodyId = "obstacle-body";
  obstacleBody.nodeId = "obstacle-node";
  obstacleBody.motion = PhPhysicsBodyMotion::Static;
  obstacleBody.worldTransform.setPosition({0.0f, 1.0f, 0.0f});
  obstacleBody.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.5f * std::numbers::pi_v<float>));
  snapshot.bodies.push_back(obstacleBody);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  bool hitObstacle = false;
  bool cardsCollided = false;
  int stalledSteps = 0;
  int maximumStalledSteps = 0;
  for (int i = 0; i < 360; ++i) {
    world->step(1.0 / 60.0);
    for (const auto &contact : world->drainContactEvents()) {
      hitObstacle = hitObstacle || contact.bodyA == obstacleBody.bodyId ||
                    contact.bodyB == obstacleBody.bodyId;
      cardsCollided =
          cardsCollided ||
          ((contact.bodyA == "body" && contact.bodyB == secondBody.bodyId) ||
           (contact.bodyB == "body" && contact.bodyA == secondBody.bodyId));
    }
    if (hitObstacle && cardsCollided) {
      PhPhysicsWriteBack current;
      world->writeBack(current);
      const auto *first = findBody(current, "body");
      const auto *second = findBody(current, secondBody.bodyId);
      ASSERT_NE(first, nullptr);
      ASSERT_NE(second, nullptr);
      const bool aboveObstacle = first->worldTransform.position().y() > 0.85f ||
                                 second->worldTransform.position().y() > 0.85f;
      const bool stopped = first->linearVelocity.norm() < 0.05f &&
                           second->linearVelocity.norm() < 0.05f;
      stalledSteps = aboveObstacle && stopped ? stalledSteps + 1 : 0;
      maximumStalledSteps = std::max(maximumStalledSteps, stalledSteps);
    }
  }

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *first = findBody(writeBack, "body");
  const auto *second = findBody(writeBack, secondBody.bodyId);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_TRUE(hitObstacle);
  EXPECT_TRUE(cardsCollided);
  EXPECT_LT(first->worldTransform.position().y(), 0.5f);
  EXPECT_LT(second->worldTransform.position().y(), 0.5f);
  EXPECT_LE(maximumStalledSteps, 2);
}

TEST(PhantomJoltWorldTest, CardCornerDoesNotStickToASupportedCardFace) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({0.04f, 0.135f, 0.0f});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.8f));
  snapshot.bodies[0].linearVelocity = {0.0f, -0.5f, 0.0f};

  auto supportedCard = snapshot.bodies[0];
  supportedCard.bodyId = "supported-card";
  supportedCard.nodeId = "supported-card-node";
  supportedCard.worldTransform.setPosition({-0.03f, 0.06035f, 0.0f});
  supportedCard.worldTransform.setRotation(PhQuaternionf::Identity());
  supportedCard.linearVelocity.setZero();
  snapshot.bodies.push_back(supportedCard);
  auto supportedCollider = snapshot.colliders[0];
  supportedCollider.colliderId = "supported-card-collider";
  supportedCollider.nodeId = supportedCard.nodeId;
  supportedCollider.bodyId = supportedCard.bodyId;
  snapshot.colliders.push_back(supportedCollider);

  PhCollisionShapeDesc obstacleShape;
  obstacleShape.shapeId = "obstacle-shape";
  obstacleShape.type = PhCollisionShapeType::Capsule;
  obstacleShape.radius = 0.03f;
  obstacleShape.height = 0.2f;
  snapshot.shapes.push_back(obstacleShape);
  PhPhysicsColliderDesc obstacleCollider;
  obstacleCollider.colliderId = "obstacle-collider";
  obstacleCollider.nodeId = "obstacle-node";
  obstacleCollider.bodyId = "obstacle-body";
  obstacleCollider.shapeId = obstacleShape.shapeId;
  obstacleCollider.materialId = "mat";
  snapshot.colliders.push_back(obstacleCollider);
  PhPhysicsBodyDesc obstacleBody;
  obstacleBody.bodyId = "obstacle-body";
  obstacleBody.nodeId = "obstacle-node";
  obstacleBody.motion = PhPhysicsBodyMotion::Static;
  obstacleBody.worldTransform.setPosition({-0.03f, 0.03f, 0.0f});
  obstacleBody.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitX(), 0.5f * std::numbers::pi_v<float>));
  snapshot.bodies.push_back(obstacleBody);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  bool cardsCollided = false;
  int slowSteps = 0;
  int maximumSlowSteps = 0;
  float maximumAngularSpeed = 0.0f;
  float maximumSupportedAngularSpeed = 0.0f;
  for (int i = 0; i < 120; ++i) {
    world->step(1.0 / 240.0);
    for (const auto &contact : world->drainContactEvents()) {
      cardsCollided =
          cardsCollided ||
          ((contact.bodyA == "body" && contact.bodyB == supportedCard.bodyId) ||
           (contact.bodyB == "body" && contact.bodyA == supportedCard.bodyId));
    }
    if (!cardsCollided)
      continue;
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    const auto *falling = findBody(writeBack, "body");
    const auto *supported = findBody(writeBack, supportedCard.bodyId);
    ASSERT_NE(falling, nullptr);
    ASSERT_NE(supported, nullptr);
    maximumAngularSpeed =
        std::max(maximumAngularSpeed, falling->angularVelocity.norm());
    maximumSupportedAngularSpeed = std::max(maximumSupportedAngularSpeed,
                                            supported->angularVelocity.norm());
    const bool aboveObstacle = falling->worldTransform.position().y() > 0.04f;
    slowSteps = aboveObstacle && falling->linearVelocity.norm() < 0.05f
                    ? slowSteps + 1
                    : 0;
    maximumSlowSteps = std::max(maximumSlowSteps, slowSteps);
  }

  EXPECT_TRUE(cardsCollided);
  EXPECT_GT(maximumAngularSpeed, 2.0f);
  EXPECT_LT(maximumSupportedAngularSpeed, 2.0f);
  EXPECT_LE(maximumSlowSteps, 2);
}

TEST(PhantomJoltWorldTest, AirborneCardStackDoesNotTreatItselfAsGround) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity = {0.0f, -0.1f, 0.0f};
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 1.0f, 0.0f});

  auto secondBody = snapshot.bodies[0];
  secondBody.bodyId = "second-body";
  secondBody.nodeId = "second-node";
  secondBody.worldTransform.setPosition({0.0f, 1.001f, 0.0f});
  secondBody.linearVelocity = {0.0f, -0.01f, 0.0f};
  snapshot.bodies.push_back(secondBody);
  auto secondCollider = snapshot.colliders[0];
  secondCollider.bodyId = secondBody.bodyId;
  secondCollider.nodeId = secondBody.nodeId;
  secondCollider.colliderId = "second-collider";
  snapshot.colliders.push_back(secondCollider);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  bool collided = false;
  for (int i = 0; i < 300; ++i) {
    world->step(1.0 / 60.0);
    collided = collided || !world->drainContactEvents().empty();
  }

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *first = findBody(writeBack, "body");
  const auto *second = findBody(writeBack, secondBody.bodyId);
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  EXPECT_TRUE(collided);
  EXPECT_LT(first->worldTransform.position().y(), 0.5f);
  EXPECT_LT(second->worldTransform.position().y(), 0.5f);
}

TEST(PhantomJoltWorldTest, AirborneCornerImpactKeepsFallingMomentum) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;
  snapshot.materials[0].friction = 0.1f;
  snapshot.shapes[0].halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.bodies[0].mass = 0.000184f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].worldTransform.setPosition({0.025f, 1.0f, 0.0f});
  snapshot.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), 0.78f));
  snapshot.bodies[0].linearVelocity = {0.0f, -1.0f, 0.0f};

  auto secondBody = snapshot.bodies[0];
  secondBody.bodyId = "second-body";
  secondBody.nodeId = "second-node";
  secondBody.worldTransform.setPosition({-0.02f, 0.92f, 0.0f});
  secondBody.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), -0.62f));
  secondBody.linearVelocity.setZero();
  snapshot.bodies.push_back(secondBody);
  auto secondCollider = snapshot.colliders[0];
  secondCollider.bodyId = secondBody.bodyId;
  secondCollider.nodeId = secondBody.nodeId;
  secondCollider.colliderId = "second-collider";
  snapshot.colliders.push_back(secondCollider);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  bool collided = false;
  float meanVerticalSpeedAfterImpact = 0.0f;
  float fasterCardSpeedAfterImpact = 0.0f;
  for (int i = 0; i < 30; ++i) {
    world->step(1.0 / 60.0);
    if (world->drainContactEvents().empty())
      continue;
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    const auto *first = findBody(writeBack, "body");
    const auto *second = findBody(writeBack, secondBody.bodyId);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    collided = true;
    meanVerticalSpeedAfterImpact =
        0.5f * (first->linearVelocity.y() + second->linearVelocity.y());
    fasterCardSpeedAfterImpact = std::max(std::abs(first->linearVelocity.y()),
                                          std::abs(second->linearVelocity.y()));
    break;
  }

  EXPECT_TRUE(collided);
  EXPECT_LT(meanVerticalSpeedAfterImpact, -0.3f);
  EXPECT_GT(fasterCardSpeedAfterImpact, 0.3f);
}

TEST(PhantomJoltWorldTest, CardFanClearsObstacleAndSettlesQuietlyOnPlane) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "card-fan";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  snapshot.world.fluidDensity = 1.225f;
  snapshot.world.fluidViscosity = 1.8e-5f;

  PhPhysicsMaterialDesc material;
  material.materialId = "card-material";
  material.friction = 0.1f;
  snapshot.materials.push_back(material);

  PhCollisionShapeDesc cardShape;
  cardShape.shapeId = "card-shape";
  cardShape.type = PhCollisionShapeType::Box;
  cardShape.halfExtents = {0.047f, 0.00035f, 0.032f};
  snapshot.shapes.push_back(cardShape);

  constexpr float degrees = std::numbers::pi_v<float> / 180.0f;
  const PhQuaternionf basis(PhVector3f::UnitX(), -90.0f * degrees);
  PhVector3f initialCentroid = PhVector3f::Zero();
  for (int index = 0; index < 20; ++index) {
    PhPhysicsBodyDesc body;
    body.bodyId = "card-" + std::to_string(index);
    body.nodeId = body.bodyId;
    body.motion = PhPhysicsBodyMotion::Dynamic;
    body.mass = 0.000184f;
    body.fluidModel = PhPhysicsFluidModel::Aerodynamic;
    body.angularDrag = 0.5f;
    body.kuttaLift = 2.0f;
    body.magnusLift = 1.0f;
    body.worldTransform.setPosition(
        {0.005f * index, 1.0f - 0.005f * index, 0.04f - 0.003f * index});
    const PhQuaternionf mujocoRotation = PhQuaternionf::fromEuler(
        (-100.0f - 3.0f * index) * degrees, 180.0f * degrees, 0.0f);
    body.worldTransform.setRotation(basis * mujocoRotation * basis.inverse());
    initialCentroid += body.worldTransform.position();
    snapshot.bodies.push_back(body);

    PhPhysicsColliderDesc collider;
    collider.colliderId = body.bodyId + "-collider";
    collider.nodeId = body.nodeId;
    collider.bodyId = body.bodyId;
    collider.shapeId = cardShape.shapeId;
    collider.materialId = material.materialId;
    snapshot.colliders.push_back(collider);
  }
  initialCentroid /= 20.0f;
  float initialHorizontalRadius = 0.0f;
  for (const auto &body : snapshot.bodies) {
    const PhVector3f delta = body.worldTransform.position() - initialCentroid;
    initialHorizontalRadius += std::hypot(delta.x(), delta.z());
  }
  initialHorizontalRadius /= 20.0f;

  PhCollisionShapeDesc obstacleShape;
  obstacleShape.shapeId = "obstacle-shape";
  obstacleShape.type = PhCollisionShapeType::Capsule;
  obstacleShape.radius = 0.03f;
  obstacleShape.height = 0.26f;
  snapshot.shapes.push_back(obstacleShape);
  PhPhysicsBodyDesc obstacle;
  obstacle.bodyId = "obstacle";
  obstacle.nodeId = "obstacle";
  obstacle.motion = PhPhysicsBodyMotion::Static;
  obstacle.worldTransform.setPosition({0.1f, 0.7f, 0.0f});
  obstacle.worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitX(), 0.5f * std::numbers::pi_v<float>));
  snapshot.bodies.push_back(obstacle);
  PhPhysicsColliderDesc obstacleCollider;
  obstacleCollider.colliderId = "obstacle-collider";
  obstacleCollider.nodeId = obstacle.nodeId;
  obstacleCollider.bodyId = obstacle.bodyId;
  obstacleCollider.shapeId = obstacleShape.shapeId;
  obstacleCollider.materialId = material.materialId;
  snapshot.colliders.push_back(obstacleCollider);
  addGround(snapshot);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  std::unordered_map<std::string, bool> armed;
  std::unordered_map<std::string, int> stillFrames;
  int maximumAirborneStillFrames = 0;
  float earlyHorizontalRadius = 0.0f;
  float lateFloorPointSpeed = 0.0f;
  int lateFloorSamples = 0;
  PhPhysicsWriteBack writeBack;
  for (int frame = 0; frame < 240; ++frame) {
    world->step(1.0 / 60.0);
    writeBack.bodies.clear();
    world->writeBack(writeBack);
    if (frame == 9) {
      for (const auto &body : writeBack.bodies) {
        const PhVector3f delta =
            body.worldTransform.position() - initialCentroid;
        earlyHorizontalRadius += std::hypot(delta.x(), delta.z());
      }
      earlyHorizontalRadius /= static_cast<float>(writeBack.bodies.size());
    }
    for (const auto &body : writeBack.bodies) {
      const float pointSpeed =
          body.linearVelocity.norm() + 0.05f * body.angularVelocity.norm();
      armed[body.bodyId] = armed[body.bodyId] || pointSpeed > 0.1f;
      stillFrames[body.bodyId] =
          armed[body.bodyId] && body.worldTransform.position().y() > 0.1f &&
                  pointSpeed < 0.05f
              ? stillFrames[body.bodyId] + 1
              : 0;
      maximumAirborneStillFrames =
          std::max(maximumAirborneStillFrames, stillFrames[body.bodyId]);
      if (frame >= 180 && body.worldTransform.position().y() < 0.1f) {
        lateFloorPointSpeed += pointSpeed;
        ++lateFloorSamples;
      }
    }
  }

  int airborneCards = 0;
  int tiltedFloorCards = 0;
  int movingFloorCards = 0;
  for (const auto &body : writeBack.bodies) {
    const float y = body.worldTransform.position().y();
    if (y > 0.15f)
      ++airborneCards;
    if (y >= 0.1f)
      continue;
    const float pointSpeed =
        body.linearVelocity.norm() + 0.05f * body.angularVelocity.norm();
    if (pointSpeed > 0.05f)
      ++movingFloorCards;
    const PhVector3f normal =
        body.worldTransform.rotation() * PhVector3f::UnitY();
    if (std::abs(normal.y()) < 0.95f)
      ++tiltedFloorCards;
  }
  ASSERT_GT(lateFloorSamples, 0);
  const float meanLateFloorPointSpeed =
      lateFloorPointSpeed / static_cast<float>(lateFloorSamples);
  EXPECT_LE(earlyHorizontalRadius, initialHorizontalRadius + 0.01f);
  EXPECT_LE(maximumAirborneStillFrames, 2);
  EXPECT_EQ(airborneCards, 0);
  // A pile of thin cards is chaotic: the slide left in it differs between
  // compilers (0.023 with MSVC, 0.033 with GCC 14).
  EXPECT_LE(meanLateFloorPointSpeed, 0.04f);
  EXPECT_LE(movingFloorCards, 2);
  EXPECT_LE(tiltedFloorCards, 1);
}

TEST(PhantomJoltWorldTest, UsesCommonExponentialDampingRate) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.gravity.setZero();
  snapshot.world.substeps = 12;
  snapshot.bodies[0].linearVelocity = {10.0f, 0.0f, 0.0f};
  snapshot.bodies[0].linearDamping = 0.7f;

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->linearVelocity.x(), 10.0f * std::exp(-0.7f), 0.02f);
}

TEST(PhantomJoltWorldTest, PreservesBodyOriginWithExplicitMassFrame) {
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

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *result = findBody(writeBack, "body");
  ASSERT_NE(result, nullptr);
  const PhVector3f center =
      result->worldTransform.position() +
      result->worldTransform.rotation() * body.centerOfMass;
  EXPECT_NEAR((center - initialCenter).norm(), 0.0f, 1e-3f);
  EXPECT_GT((result->worldTransform.position() - body.worldTransform.position())
                .norm(),
            0.01f);
}

TEST(PhantomJoltWorldTest, HonorsMutualLayerMasks) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.colliders[0].layer = 2;
  snapshot.colliders[0].mask = 2;
  addGround(snapshot);
  snapshot.colliders[1].layer = 1;
  snapshot.colliders[1].mask = 1;

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 90; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_LT(body->worldTransform.position().y(), -1.0f);
}

TEST(PhantomJoltWorldTest, ExcludedBodiesPassEachOther) {
  auto snapshot = makeFallingBoxSnapshot();
  addGround(snapshot);
  // Stated on either of them.
  snapshot.bodies[1].collisionExclusions = {snapshot.bodies[0].bodyId};

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 90; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_LT(body->worldTransform.position().y(), -1.0f);
}

TEST(PhantomJoltWorldTest, UsesEachCompoundCollidersMaterial) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "compound-materials";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};

  PhCollisionShapeDesc ballShape;
  ballShape.shapeId = "ball-shape";
  ballShape.type = PhCollisionShapeType::Sphere;
  ballShape.radius = 0.1f;
  snapshot.shapes.push_back(ballShape);
  PhCollisionShapeDesc padShape;
  padShape.shapeId = "pad-shape";
  padShape.type = PhCollisionShapeType::Box;
  padShape.halfExtents = {0.4f, 0.05f, 0.4f};
  snapshot.shapes.push_back(padShape);

  for (const auto &[id, restitution] :
       std::array<std::pair<const char *, float>, 3>{
           {{"ball-material", 1.0f},
            {"dull-material", 0.0f},
            {"bounce-material", 1.0f}}}) {
    PhPhysicsMaterialDesc material;
    material.materialId = id;
    material.friction = 0.0f;
    material.restitution = restitution;
    snapshot.materials.push_back(material);
  }

  PhPhysicsBodyDesc ground;
  ground.bodyId = "ground";
  ground.nodeId = "ground";
  ground.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(ground);
  for (const auto &[id, x, material] :
       std::array<std::tuple<const char *, float, const char *>, 2>{
           {{"dull-pad", -0.6f, "dull-material"},
            {"bounce-pad", 0.6f, "bounce-material"}}}) {
    PhPhysicsColliderDesc collider;
    collider.colliderId = id;
    collider.nodeId = id;
    collider.bodyId = ground.bodyId;
    collider.shapeId = padShape.shapeId;
    collider.materialId = material;
    collider.localTransform.setPosition({x, 0.0f, 0.0f});
    snapshot.colliders.push_back(collider);
  }

  for (const auto &[id, x] : std::array<std::pair<const char *, float>, 2>{
           {{"dull-ball", -0.6f}, {"bounce-ball", 0.6f}}}) {
    PhPhysicsBodyDesc body;
    body.bodyId = id;
    body.nodeId = id;
    body.motion = PhPhysicsBodyMotion::Dynamic;
    body.worldTransform.setPosition({x, 1.0f, 0.0f});
    snapshot.bodies.push_back(body);
    PhPhysicsColliderDesc collider;
    collider.colliderId = std::string(id) + "-collider";
    collider.nodeId = id;
    collider.bodyId = id;
    collider.shapeId = ballShape.shapeId;
    collider.materialId = "ball-material";
    snapshot.colliders.push_back(collider);
  }

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 38; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *dull = findBody(writeBack, "dull-ball");
  const auto *bounce = findBody(writeBack, "bounce-ball");
  ASSERT_NE(dull, nullptr);
  ASSERT_NE(bounce, nullptr);
  EXPECT_GT(bounce->worldTransform.position().y(),
            dull->worldTransform.position().y() + 0.15f);
  EXPECT_GT(bounce->linearVelocity.y(), 0.5f);
}

namespace {
// A serial two-link arm (matching how a real model couples joints in a chain,
// not a closed loop): link "a" hinges to a static anchor, link "b" hinges to
// "a". A joint coupling gears the second joint to the first, j_b = ratio * j_a.
PhPhysicsSceneSnapshot makeCoupledChain(float ratio) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f}; // gravity swings the driver
  snapshot.world.substeps = 1;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
  snapshot.materials.push_back(material);

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor";
  anchor.motion = PhPhysicsBodyMotion::Static;
  // Kept far from the links so the static anchor box cannot collide with the
  // arm (the hinge pivot is derived from the link's frame, not the anchor's).
  anchor.worldTransform.setPosition({0.0f, 5.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsColliderDesc anchorCollider;
  anchorCollider.colliderId = "c_anchor";
  anchorCollider.nodeId = "anchor";
  anchorCollider.bodyId = "anchor";
  anchorCollider.shapeId = "box";
  anchorCollider.materialId = "mat";
  snapshot.colliders.push_back(anchorCollider);

  // Links are separated along z so the two arm boxes never touch each other.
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
    collider.materialId = "mat";
    snapshot.colliders.push_back(collider);

    PhPhysicsJointDesc joint;
    joint.jointId = std::string("j_") + id;
    joint.bodyId = id;
    joint.connectedBodyId = parent;
    joint.type = PhPhysicsJointType::Hinge;
    joint.anchor = {-0.2f, 0.0f, 0.0f}; // pivot at the link's near end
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

const PhPhysicsBodyWriteBack *body(const PhPhysicsWriteBack &wb,
                                   const std::string &id) {
  for (const auto &b : wb.bodies)
    if (b.bodyId == id)
      return &b;
  return nullptr;
}

float rotationAngle(const PhQuaternionf &q) {
  return 2.0f * std::acos(std::min(std::abs(q.w()), 1.0f));
}
} // namespace

// A joint-coupling equality gears two hinges in a chain together: gravity
// swings the driver joint and the dependent joint tracks it by the coupling
// ratio.
TEST(PhantomJoltWorldTest, JointCouplingGearsTwoHinges) {
  PhPhysicsSceneSnapshot snapshot = makeCoupledChain(0.5f);
  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 55; ++i)
    world->step(1.0 / 240.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *a = body(wb, "a");
  const auto *b = body(wb, "b");
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  // j_a is a's rotation relative to the static anchor (its world rotation);
  // j_b is b's rotation relative to a.
  const float jointA = rotationAngle(a->worldTransform.rotation());
  const float jointB = rotationAngle(a->worldTransform.rotation().conjugate() *
                                     b->worldTransform.rotation());
  ASSERT_GT(jointA, 0.05f) << "the driver joint did not swing";
  ASSERT_LT(jointA, 1.4f) << "swing too large to measure faithfully";
  EXPECT_NEAR(jointB, 0.5f * jointA, 0.25f * jointA + 0.03f);
}

// Adhesion pulls a body toward what it touches: a box driven with adhesion to
// the floor resists an upward kick that would otherwise launch it.
TEST(PhantomJoltWorldTest, AdhesionHoldsABodyToTheFloor) {
  auto build = [](bool adhere) {
    PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
    addGround(snapshot);
    snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.5f, 0.0f});
    snapshot.bodies[0].linearVelocity = {0.0f, 3.0f, 0.0f}; // upward kick
    if (adhere) {
      PhPhysicsActuatorDesc act;
      act.actuatorId = "stick";
      act.target = PhPhysicsActuatorTarget::Body;
      act.targetId = "body";
      act.gain = 500.0f;
      act.ctrlMin = 0.0f;
      act.ctrlMax = 1.0f;
      act.control = 1.0f;
      snapshot.actuators.push_back(act);
    }
    return snapshot;
  };

  PhJoltProvider provider;
  auto runPeak = [&](bool adhere) {
    auto snapshot = build(adhere);
    auto world = provider.createWorld(snapshot.world);
    world->rebuild(snapshot);
    float peak = 0.5f;
    for (int i = 0; i < 60; ++i) {
      world->step(1.0 / 120.0);
      PhPhysicsWriteBack wb;
      world->writeBack(wb);
      peak = std::max(peak, wb.bodies.empty()
                                ? 0.5f
                                : wb.bodies[0].worldTransform.position().y());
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
TEST(PhantomJoltWorldTest, JointActuatorHoldsHingeAtPositionTarget) {
  PhPhysicsSceneSnapshot snapshot;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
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
  anchorCollider.materialId = "mat";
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
  collider.materialId = "mat";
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

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *armWb = body(wb, "arm");
  ASSERT_NE(armWb, nullptr);
  const float angle = rotationAngle(armWb->worldTransform.rotation());
  EXPECT_LT(angle, 0.15f) << "the servo should hold the arm near level";
}

// A Velocity-target joint actuator spins a hinge toward a target angular
// speed rather than leaving it undriven.
TEST(PhantomJoltWorldTest, JointActuatorDrivesHingeAtVelocityTarget) {
  PhPhysicsSceneSnapshot snapshot;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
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
  anchorCollider.materialId = "mat";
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
  collider.materialId = "mat";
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

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *armWb = body(wb, "arm");
  ASSERT_NE(armWb, nullptr);
  EXPECT_NEAR(armWb->angularVelocity.z(), 1.0f, 0.3f)
      << "the joint should spin up toward the target angular velocity";
}

// A static body with no collider geometry (MJCF's implicit worldbody, or any
// body kept purely as a mount) must still exist so a joint can anchor to it.
// Regression: it was being skipped, which silently dropped every joint hanging
// off it and let the whole mechanism free-fall.
TEST(PhantomJoltWorldTest, ColliderlessMountBodyStillAnchorsAJoint) {
  PhPhysicsSceneSnapshot snapshot;

  PhCollisionShapeDesc box;
  box.shapeId = "box";
  box.type = PhCollisionShapeType::Box;
  box.halfExtents = {0.2f, 0.05f, 0.05f};
  snapshot.shapes.push_back(box);
  PhPhysicsMaterialDesc material;
  material.materialId = "mat";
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
  collider.materialId = "mat";
  snapshot.colliders.push_back(collider);

  PhPhysicsJointDesc joint;
  joint.jointId = "j_arm";
  joint.bodyId = "arm";
  joint.connectedBodyId = "mount"; // hinge anchored to the colliderless body
  joint.type = PhPhysicsJointType::Hinge;
  joint.anchor = {-0.5f, 0.0f, 0.0f};
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const auto *armWb = body(wb, "arm");
  ASSERT_NE(armWb, nullptr);
  // Held by the hinge, the arm swings down about the pivot but its pivot end
  // stays put -- it must not free-fall away as it did when the mount vanished.
  EXPECT_GT(armWb->worldTransform.position().y(), -1.0f)
      << "the arm free-fell -- its mount body was dropped";
}

// A pulley tendon must import and simulate on Jolt without diverging.
TEST(PhantomJoltWorldTest, PulleyTendonStaysBounded) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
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
      {"body", {0.0f, 0.5f, 0.0f}, 0.0f},
  };
  snapshot.tendons.push_back(tendon);

  PhJoltProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 120.0);

  PhPhysicsWriteBack wb;
  const PhPhysicsBodyWriteBack *body = nullptr;
  world->writeBack(wb);
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      body = &b;
  ASSERT_NE(body, nullptr);
  EXPECT_FALSE(std::isnan(body->worldTransform.position().y()));
  EXPECT_LT(body->worldTransform.position().norm(), 20.0f);
}
