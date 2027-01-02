#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#if defined(PH_TEST_BULLET)
#include <PhBulletProvider.hpp>
#endif
#if defined(PH_TEST_JOLT)
#include <PhJoltProvider.hpp>
#endif
#include <core/PhLog.hpp>
#include <core/PhMesh3d.hpp>
#include <physics/PhPhysicsWorld.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <tuple>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <gtest/gtest.h>
#include <mujoco/mujoco.h>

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

PhPhysicsSceneSnapshot makeSurfaceVelocitySnapshot(bool movingSurface) {
  PhPhysicsSceneSnapshot snapshot;
  snapshot.world.sceneId = "surface-velocity-test";
  snapshot.world.gravity = {0.0f, -9.80665f, 0.0f};
  snapshot.world.substeps = 2;

  PhCollisionShapeDesc beltShape;
  beltShape.shapeId = "belt-shape";
  beltShape.type = PhCollisionShapeType::Box;
  beltShape.halfExtents = {2.0f, 0.1f, 2.0f};
  snapshot.shapes.push_back(beltShape);
  PhCollisionShapeDesc boxShape;
  boxShape.shapeId = "box-shape";
  boxShape.type = PhCollisionShapeType::Box;
  boxShape.halfExtents = {0.25f, 0.25f, 0.25f};
  snapshot.shapes.push_back(boxShape);

  PhPhysicsMaterialDesc material;
  material.materialId = "surface-material";
  material.friction = 1.0f;
  snapshot.materials.push_back(material);

  PhPhysicsColliderDesc belt;
  belt.colliderId = "belt-collider";
  belt.nodeId = "belt-node";
  belt.bodyId = "belt-body";
  belt.shapeId = beltShape.shapeId;
  belt.materialId = material.materialId;
  if (movingSurface)
    belt.surfaceLinearVelocity = {1.0f, 0.0f, 0.0f};
  snapshot.colliders.push_back(belt);

  PhPhysicsColliderDesc box;
  box.colliderId = "box-collider";
  box.nodeId = "box-node";
  box.bodyId = "box-body";
  box.shapeId = boxShape.shapeId;
  box.materialId = material.materialId;
  snapshot.colliders.push_back(box);

  PhPhysicsBodyDesc beltBody;
  beltBody.bodyId = belt.bodyId;
  beltBody.nodeId = belt.nodeId;
  beltBody.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(beltBody);

  PhPhysicsBodyDesc boxBody;
  boxBody.bodyId = box.bodyId;
  boxBody.nodeId = box.nodeId;
  boxBody.motion = PhPhysicsBodyMotion::Dynamic;
  boxBody.worldTransform.setPosition({0.0f, 0.35f, 0.0f});
  boxBody.mass = 1.0f;
  boxBody.sleepEnabled = false;
  snapshot.bodies.push_back(boxBody);
  return snapshot;
}

const PhPhysicsBodyWriteBack *findBody(const PhPhysicsWriteBack &writeBack,
                                       const std::string &bodyId) {
  for (const auto &body : writeBack.bodies)
    if (body.bodyId == bodyId)
      return &body;
  return nullptr;
}

} // namespace

TEST(PhantomMujocoProviderTest, CreatesMujocoPhysicsWorld) {
  PhMujocoProvider provider;
  EXPECT_EQ(provider.name(), "mujoco");

  const auto caps = provider.capabilities();
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::RigidBodies));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Joints));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Articulations));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Raycasts));
  // The constraint kinds an imported MJCF actually relies on.
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Tendons));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Actuators));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::ContinuousCollision));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::AxisLocks));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::Sleeping));
  EXPECT_FALSE(caps.supports(PhPhysicsFeature::MaterialCombine));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::AerodynamicLift));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::Deformables));
  EXPECT_TRUE(caps.supports(PhPhysicsFeature::SurfaceVelocity));

  auto world = provider.createWorld({});
  ASSERT_NE(world, nullptr);
}

TEST(PhantomMujocoWorldTest, SurfaceVelocityConveysAcrossBackends) {
  const auto run = [](PhPhysicsProvider &provider, bool movingSurface) {
    auto snapshot = makeSurfaceVelocitySnapshot(movingSurface);
    auto world = provider.createWorld(snapshot.world);
    EXPECT_NE(world, nullptr);
    if (!world)
      return PhPhysicsWriteBack{};
    world->rebuild(snapshot);
    for (int step = 0; step < 240; ++step)
      world->step(1.0 / 120.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    return writeBack;
  };
  const auto verify = [&](PhPhysicsProvider &provider) {
    SCOPED_TRACE(provider.name());
    const auto stationary = run(provider, false);
    const auto moving = run(provider, true);
    const auto *stationaryBox = findBody(stationary, "box-body");
    const auto *movingBox = findBody(moving, "box-body");
    ASSERT_NE(stationaryBox, nullptr);
    ASSERT_NE(movingBox, nullptr);
    EXPECT_GT(movingBox->worldTransform.position().x() -
                  stationaryBox->worldTransform.position().x(),
              0.2f)
        << "stationary=" << stationaryBox->worldTransform.position().transpose()
        << " moving=" << movingBox->worldTransform.position().transpose()
        << " velocity=" << movingBox->linearVelocity.transpose();
  };

  PhMujocoProvider mujoco;
  verify(mujoco);
#if defined(PH_TEST_JOLT)
  PhJoltProvider jolt;
  verify(jolt);
#endif
#if defined(PH_TEST_BULLET)
  PhBulletProvider bullet;
  verify(bullet);
#endif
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

namespace {

PhPhysicsSceneSnapshot makeWrenchedBoxSnapshot() {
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
  return snapshot;
}

} // namespace

TEST(PhantomMujocoWorldTest, AWrenchPushesTheBodyInItsOwnFrame) {
  auto snapshot = makeWrenchedBoxSnapshot();
  PhMujocoProvider provider;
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

// A push that changes every frame (VRM's springs) takes effect at once, and
// does not compile the model again each time.
TEST(PhantomMujocoWorldTest, AWrenchsGearChangesWithoutACompile) {
  auto snapshot = makeWrenchedBoxSnapshot();
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->syncFromScene(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);

  snapshot.actuators[0].forceGear = {0.0f, 0.0f, -1.0f};
  world->syncFromScene(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  // Half a second each way: stopped, but not back where it began.
  EXPECT_NEAR(body->linearVelocity.x(), 0.0f, 0.05f);
  EXPECT_GT(body->worldTransform.position().x(), 0.2f);

  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000; ++i) {
    snapshot.actuators[0].forceGear = {0.0f, 0.0f, static_cast<float>(i % 7)};
    world->syncFromScene(snapshot);
  }
  const std::chrono::duration<double> spent =
      std::chrono::steady_clock::now() - start;
  EXPECT_LT(spent.count(), 0.5) << "1000 compiles would take far longer";
}

TEST(PhantomMujocoWorldTest, CommonBuoyancyCanBalanceGravity) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.fluidDensity = 1.0f;
  snapshot.bodies[0].fluidModel = PhPhysicsFluidModel::Drag;
  snapshot.bodies[0].buoyancyScale = 1.0f;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->worldTransform.position().y(), 2.0f, 0.01f);
  EXPECT_NEAR(body->linearVelocity.y(), 0.0f, 0.01f);
}

TEST(PhantomMujocoWorldTest, UsesCommonExponentialDampingRate) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.substeps = 12;
  snapshot.world.gravity.setZero();
  snapshot.bodies[0].linearVelocity = {10.0f, 0.0f, 0.0f};
  snapshot.bodies[0].linearDamping = 0.7f;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->step(1.0);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const auto *body = findBody(writeBack, "body");
  ASSERT_NE(body, nullptr);
  EXPECT_NEAR(body->linearVelocity.x(), 10.0f * std::exp(-0.7f), 0.02f);
}

TEST(PhantomMujocoWorldTest, PreservesBodyOriginWithExplicitMassFrame) {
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

  PhMujocoProvider provider;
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

TEST(PhantomMujocoWorldTest, HonorsMutualLayerMasks) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.colliders[0].layer = 2;
  snapshot.colliders[0].mask = 2;

  PhCollisionShapeDesc groundShape;
  groundShape.shapeId = "ground-shape";
  groundShape.type = PhCollisionShapeType::Plane;
  snapshot.shapes.push_back(groundShape);
  PhPhysicsColliderDesc groundCollider;
  groundCollider.colliderId = "ground-collider";
  groundCollider.nodeId = "ground-node";
  groundCollider.bodyId = "ground-body";
  groundCollider.shapeId = groundShape.shapeId;
  groundCollider.materialId = "mat";
  groundCollider.layer = 1;
  groundCollider.mask = 1;
  snapshot.colliders.push_back(groundCollider);
  PhPhysicsBodyDesc groundBody;
  groundBody.bodyId = "ground-body";
  groundBody.nodeId = "ground-node";
  groundBody.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(groundBody);

  PhMujocoProvider provider;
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

namespace {

// A second box hinged to the first, with a servo on the hinge: a robot's link,
// as PhRobotComponent3d leaves it when it follows one.
void addHingedBox(PhPhysicsSceneSnapshot &snapshot,
                  PhPhysicsBodyMotion motion) {
  PhPhysicsColliderDesc collider = snapshot.colliders[0];
  collider.colliderId = "link-collider";
  collider.nodeId = "link-node";
  collider.bodyId = "link";
  snapshot.colliders.push_back(collider);

  PhPhysicsBodyDesc link = snapshot.bodies[0];
  link.bodyId = "link";
  link.nodeId = "link-node";
  link.motion = motion;
  link.worldTransform.setPosition({0.0f, 4.0f, 0.0f});
  snapshot.bodies.push_back(link);

  PhPhysicsJointDesc hinge;
  hinge.jointId = "hinge";
  hinge.bodyId = "link";
  hinge.connectedBodyId = "body";
  hinge.type = PhPhysicsJointType::Hinge;
  hinge.axis = {1.0f, 0.0f, 0.0f};
  snapshot.joints.push_back(hinge);

  PhPhysicsActuatorDesc servo;
  servo.actuatorId = "servo";
  servo.targetId = "hinge";
  servo.type = PhPhysicsActuatorType::Position;
  servo.gain = 50.0f;
  snapshot.actuators.push_back(servo);
}

} // namespace

// MuJoCo refuses a mocap body anywhere but directly under the world, so a
// jointed link posed from outside must not be nested under its parent.
TEST(PhantomMujocoWorldTest, AKinematicLinkOfARobotStandsOnItsOwn) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Static;
  addHingedBox(snapshot, PhPhysicsBodyMotion::Kinematic);

  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  snapshot.bodies[1].worldTransform.setPosition({2.0f, 3.0f, 0.0f});
  world->syncFromScene(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {2.0f, 8.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 10.0f;
  const auto result = world->raycast(query);
  ASSERT_TRUE(result.hit) << "the link stands where its node says";
  EXPECT_EQ(result.closest.bodyId, "link");
  EXPECT_NEAR(result.closest.distance, 4.5f, 0.01f);

  // Back to being simulated: it hangs off its parent again.
  snapshot.bodies[1].motion = PhPhysicsBodyMotion::Dynamic;
  world->syncFromScene(snapshot);
  PhPhysicsWriteBack out;
  world->step(1.0 / 60.0);
  world->writeBack(out);
  EXPECT_FALSE(out.bodies.empty()) << "it compiled";
}

// What MuJoCo says goes to the engine's log, not to a MUJOCO_LOG.TXT in
// whatever directory the process was started from.
TEST(PhantomMujocoLogTest, MessagesReachTheEngineLogAndNoFile) {
  struct Capture : PhLog::Sink {
    std::vector<std::pair<PhLog::Level, std::string>> lines;
    void write(const PhLog::Record &record) override {
      lines.emplace_back(record.level, std::string(record.message));
    }
  };
  const auto capture = std::make_shared<Capture>();
  PhLog::addSink(capture);

  // One an earlier build left behind is only not to grow.
  const auto fileSize = [] {
    std::error_code error;
    const auto size = std::filesystem::file_size("MUJOCO_LOG.TXT", error);
    return error ? 0 : size;
  };
  const auto sizeBefore = fileSize();

  mju_warning("a warning of {%d}", 7);
  mjLogMessage grouped = {};
  grouped.level = mjLOG_WARNING;
  std::snprintf(grouped.subject, sizeof(grouped.subject), "a subject");
  grouped.body = "its detail";
  mju_message(&grouped);
  // Nobody asked for this topic.
  mjLogMessage timing = {};
  timing.level = mjLOG_INFO;
  timing.topic = mjTOPIC_TIME_STP;
  mju_message(&timing);

  ASSERT_EQ(capture->lines.size(), 2u);
  EXPECT_EQ(capture->lines[0].first, PhLog::Level::Warn);
  EXPECT_EQ(capture->lines[0].second, "MuJoCo: a warning of {7}");
  EXPECT_EQ(capture->lines[1].second, "MuJoCo: a subject\nits detail");
  EXPECT_EQ(fileSize(), sizeBefore);
}

// MuJoCo carries on as if an error could not return, so it must not.
TEST(PhantomMujocoLogDeathTest, AnErrorIsLoggedAndEndsTheProcess) {
  EXPECT_EXIT(mju_error("a fatal error"), testing::ExitedWithCode(EXIT_FAILURE),
              "MuJoCo: a fatal error");
}

// A world MuJoCo refuses is not compiled again until the scene changes: that
// would tie up a core for good, and flood the log.
TEST(PhantomMujocoWorldTest, ARefusedWorldIsNotCompiledAgainEveryFrame) {
  PhMujocoProvider provider;
  auto snapshot = makeFallingBoxSnapshot();
  // A plane on a body that moves: MuJoCo will not have it.
  snapshot.shapes[0].type = PhCollisionShapeType::Plane;

  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  PhPhysicsWriteBack refused;
  world->writeBack(refused);
  ASSERT_TRUE(refused.bodies.empty()) << "this scene was meant to be refused";

  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000; ++i)
    world->syncFromScene(snapshot);
  const std::chrono::duration<double> spent =
      std::chrono::steady_clock::now() - start;
  EXPECT_LT(spent.count(), 0.5) << "1000 compiles would take far longer";

  // The scene fixed, it is tried again and comes up.
  snapshot.shapes[0].type = PhCollisionShapeType::Box;
  world->syncFromScene(snapshot);
  PhPhysicsWriteBack out;
  world->writeBack(out);
  EXPECT_EQ(out.bodies.size(), 1u);
}

// Backend-specific tuning reaches the backend without the engine knowing what
// any of it means, and a world carrying someone else's settings is ignored
// rather than misread.
TEST(PhantomMujocoWorldTest, ClampsLargeModelRuntimeSettings) {
  PhMujocoSettingsResource settings;
  EXPECT_EQ(settings.memoryMegabytes(), 0);
  EXPECT_EQ(settings.threadCount(), 0);

  settings.setMemoryMegabytes(-1);
  settings.setThreadCount(-1);
  EXPECT_EQ(settings.memoryMegabytes(), 0);
  EXPECT_EQ(settings.threadCount(), 0);

  settings.setMemoryMegabytes(5000);
  settings.setThreadCount(100);
  EXPECT_EQ(settings.memoryMegabytes(), 4096);
  EXPECT_EQ(settings.threadCount(), 64);
}

TEST(PhantomMujocoWorldTest, AppliesItsOwnSettingsAndIgnoresForeignOnes) {
  auto settings = std::make_shared<PhMujocoSettingsResource>();
  settings->setIntegrator(1); // RK4
  settings->setSolver(1);     // CG
  settings->setIterations(37);
  settings->setTolerance(1e-4);

  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  snapshot.world.settings = settings;

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  // Nothing exposes mjModel, so observe the settings through behaviour: a
  // configured world still simulates rather than failing to compile.
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  ASSERT_FALSE(wb.bodies.empty());
  EXPECT_LT(wb.bodies[0].worldTransform.position().y(), 1.0f) << "did not fall";

  // A settings object from another backend must not be mistaken for ours.
  class OtherSettings : public PhPhysicsSettingsResource {};
  PhPhysicsSceneSnapshot foreign = makeFallingBoxSnapshot();
  foreign.world.settings = std::make_shared<OtherSettings>();
  auto other = provider.createWorld(foreign.world);
  ASSERT_NE(other, nullptr);
  other->rebuild(foreign);
  for (int i = 0; i < 30; ++i)
    other->step(1.0 / 60.0);
  PhPhysicsWriteBack wb2;
  other->writeBack(wb2);
  ASSERT_FALSE(wb2.bodies.empty());
  EXPECT_LT(wb2.bodies[0].worldTransform.position().y(), 1.0f);
}

// A fixed joint welds a body to its parent. MuJoCo expresses that as the
// absence of a joint, so a catch-all mapping to "hinge" quietly turns every
// weld into a free swing.
TEST(PhantomMujocoWorldTest, FixedJointWeldsInsteadOfSwinging) {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();

  // Anchor the falling box to a static parent.
  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsJointDesc joint;
  joint.jointId = "weld";
  joint.bodyId = "body";
  joint.connectedBodyId = "anchor";
  joint.type = PhPhysicsJointType::Fixed;
  joint.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(joint);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);

  const float startY = snapshot.bodies[0].worldTransform.position().y();
  for (int i = 0; i < 120; ++i)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : wb.bodies)
    if (b.bodyId == "body")
      box = &b;

  // Welded: it stays put. A hinge would have let gravity rotate it away.
  if (box)
    EXPECT_NEAR(box->worldTransform.position().y(), startY, 0.05f);
}

namespace {

// A 1 kg arm on a hinge at the world, held level by a position servo: its
// end is half a metre from the hinge, along x.
PhPhysicsSceneSnapshot makeServoArmSnapshot() {
  PhPhysicsSceneSnapshot snapshot = makeFallingBoxSnapshot();
  snapshot.shapes[0].halfExtents = {0.05f, 0.05f, 0.05f};
  snapshot.bodies[0].worldTransform.setPosition({0.5f, 2.0f, 0.0f});

  PhPhysicsBodyDesc anchor;
  anchor.bodyId = "anchor";
  anchor.nodeId = "anchor-node";
  anchor.motion = PhPhysicsBodyMotion::Static;
  anchor.worldTransform.setPosition({0.0f, 2.0f, 0.0f});
  snapshot.bodies.push_back(anchor);

  PhPhysicsJointDesc hinge;
  hinge.jointId = "hinge";
  hinge.bodyId = "body";
  hinge.connectedBodyId = "anchor";
  hinge.type = PhPhysicsJointType::Hinge;
  hinge.anchor = {-0.5f, 0.0f, 0.0f};
  hinge.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(hinge);

  PhPhysicsActuatorDesc servo;
  servo.actuatorId = "servo";
  servo.targetId = "hinge";
  servo.type = PhPhysicsActuatorType::Position;
  servo.gain = 200.0f;
  servo.damping = 5.0f;
  servo.forceMin = -20.0f;
  servo.forceMax = 20.0f;
  snapshot.actuators.push_back(servo);
  return snapshot;
}

float armHeight(PhPhysicsWorld &world) {
  PhPhysicsWriteBack writeBack;
  world.writeBack(writeBack);
  const auto *arm = findBody(writeBack, "body");
  return arm ? arm->worldTransform.position().y() : -1.0f;
}

void run(PhPhysicsWorld &world, const PhPhysicsSceneSnapshot &snapshot,
         double seconds) {
  for (int i = 0; i < static_cast<int>(seconds * 60.0); ++i) {
    world.syncFromScene(snapshot);
    world.step(1.0 / 60.0);
  }
}

} // namespace

// A servo let go (a robot's Damp: gain and damping 0) and taken up again: the
// arm drops, then comes back to where the servo holds it, without the model
// being compiled again (slow, every frame).
TEST(PhantomMujocoWorldTest, AServoLetGoAndTakenUpAgainHoldsTheSamePose) {
  auto snapshot = makeServoArmSnapshot();
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  run(*world, snapshot, 1.0);
  const float held = armHeight(*world);
  EXPECT_NEAR(held, 2.0f, 0.05f) << "held level";

  snapshot.actuators[0].gain = 0.0f;
  snapshot.actuators[0].damping = 0.0f;
  run(*world, snapshot, 0.5);
  EXPECT_LT(armHeight(*world), held - 0.2f) << "limp: it swings down";

  snapshot.actuators[0].gain = 200.0f;
  snapshot.actuators[0].damping = 5.0f;
  run(*world, snapshot, 2.0);
  EXPECT_NEAR(armHeight(*world), held, 0.05f) << "back where it was held";

  // Taking a servo up and letting it go every frame costs no compile.
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < 1000; ++i) {
    snapshot.actuators[0].gain = (i % 2) ? 200.0f : 0.0f;
    snapshot.actuators[0].forceMax = (i % 3) ? 20.0f : 10.0f;
    world->syncFromScene(snapshot);
  }
  const std::chrono::duration<double> spent =
      std::chrono::steady_clock::now() - start;
  EXPECT_LT(spent.count(), 0.5) << "1000 compiles would take far longer";
}

namespace {

// The fastest the servo arm turns while its servo swings it from level to
// `target` rad about its hinge, over `seconds`.
float fastestSwing(float noLoadSpeed, float target, double seconds) {
  auto snapshot = makeServoArmSnapshot();
  snapshot.actuators[0].noLoadSpeed = noLoadSpeed;
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  run(*world, snapshot, 0.5);
  snapshot.actuators[0].control = target;
  float fastest = 0.0f;
  for (int i = 0; i < static_cast<int>(seconds * 60.0); ++i) {
    world->syncFromScene(snapshot);
    world->step(1.0 / 60.0);
    PhPhysicsWriteBack writeBack;
    world->writeBack(writeBack);
    if (const auto *arm = findBody(writeBack, "body"))
      fastest = std::max(fastest, arm->angularVelocity.norm());
  }
  return fastest;
}

} // namespace

// An electric servo's torque-speed line (noLoadSpeed): the stiff servo arm
// swings up no faster than its no-load speed. Swung down, gravity (up to
// 4.9 N*m on the 20 N*m servo) drives it past that until the servo's braking,
// 20 * (speed / 2 - 1), holds it: 2.49 rad/s at most. It still gets where it
// is sent.
TEST(PhantomMujocoWorldTest, AServoTurnsNoFasterThanItsNoLoadSpeed) {
  const float withGravity =
      std::max(fastestSwing(2.0f, 1.2f, 1.5), fastestSwing(2.0f, -1.2f, 1.5));
  const float againstGravity =
      std::min(fastestSwing(2.0f, 1.2f, 1.5), fastestSwing(2.0f, -1.2f, 1.5));
  EXPECT_GT(fastestSwing(0.0f, -1.2f, 1.5), 4.0f) << "unlimited: it snaps";
  EXPECT_GT(fastestSwing(0.0f, 1.2f, 1.5), 4.0f) << "unlimited: it snaps";
  EXPECT_LT(againstGravity, 2.02f) << "against gravity: no faster than no-load";
  EXPECT_LT(withGravity, 2.0f * (1.0f + 4.91f / 20.0f) + 0.02f)
      << "with gravity: held where the braking takes the weight";

  auto snapshot = makeServoArmSnapshot();
  snapshot.actuators[0].noLoadSpeed = 2.0f;
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  run(*world, snapshot, 1.0);
  EXPECT_NEAR(armHeight(*world), 2.0f, 0.05f) << "full force at rest: held";
  snapshot.actuators[0].control = 1.2f;
  run(*world, snapshot, 2.0);
  EXPECT_NEAR(std::abs(armHeight(*world) - 2.0f), 0.5f * std::sin(1.2f), 0.05f)
      << "it gets there, slower";
}

namespace {

// Two weights on one cord, which bends a quarter turn at each of two fixed
// points above them. The right one is half as heavy again as the left.
PhPhysicsSceneSnapshot makeCordSnapshot(float capstanFriction) {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.world.substeps = 8;
  const auto weight = snapshot.bodies[0];
  const auto collider = snapshot.colliders[0];
  snapshot.bodies.clear();
  snapshot.colliders.clear();
  for (const auto &[id, x, mass] :
       {std::tuple{"left", -1.0f, 1.0f}, std::tuple{"right", 1.0f, 1.5f}}) {
    auto body = weight;
    body.bodyId = id;
    body.nodeId = id;
    body.worldTransform.setPosition({x, 0.0f, 0.0f});
    body.mass = mass;
    snapshot.bodies.push_back(body);
    auto shape = collider;
    shape.colliderId = std::string(id) + "-collider";
    shape.nodeId = id;
    shape.bodyId = id;
    snapshot.colliders.push_back(shape);
  }
  PhPhysicsBodyDesc beam;
  beam.bodyId = "beam";
  beam.nodeId = "beam";
  beam.motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies.push_back(beam);

  PhPhysicsTendonDesc cord;
  cord.tendonId = "cord";
  cord.attachments.resize(4);
  cord.attachments[0].bodyId = "left";
  cord.attachments[1].bodyId = "beam";
  cord.attachments[1].localAnchor = {-1.0f, 2.0f, 0.0f};
  cord.attachments[1].capstanFriction = capstanFriction;
  cord.attachments[2].bodyId = "beam";
  cord.attachments[2].localAnchor = {1.0f, 2.0f, 0.0f};
  cord.attachments[2].capstanFriction = capstanFriction;
  cord.attachments[3].bodyId = "right";
  cord.stiffness = 1.0e4f;
  cord.damping = 1.0e2f;
  cord.springMinLength = 6.0f;
  cord.springMaxLength = 6.0f;
  snapshot.tendons.push_back(cord);
  return snapshot;
}

// How far `bodyId` has come down after half a second; NaN where the world
// would not compile.
float dropOf(const PhPhysicsSceneSnapshot &snapshot,
             const std::string &bodyId) {
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack out;
  world->writeBack(out);
  const auto *body = findBody(out, bodyId);
  return body ? -body->worldTransform.position().y()
              : std::numeric_limits<float>::quiet_NaN();
}

// A square of cloth over the box of makeFallingBoxSnapshot, held still.
PhPhysicsSceneSnapshot makeClothSnapshot() {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].motion = PhPhysicsBodyMotion::Static;
  snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.0f, 0.0f});
  PhPhysicsDeformableDesc cloth;
  cloth.deformableId = "cloth";
  cloth.nodeId = "cloth";
  cloth.worldTransform.setPosition({0.0f, 0.55f, 0.0f});
  constexpr uint32_t side = 5;
  for (uint32_t z = 0; z < side; ++z)
    for (uint32_t x = 0; x < side; ++x)
      cloth.vertices.push_back({0.1f * static_cast<float>(x) - 0.2f, 0.0f,
                                0.1f * static_cast<float>(z) - 0.2f});
  for (uint32_t z = 0; z + 1 < side; ++z)
    for (uint32_t x = 0; x + 1 < side; ++x) {
      const uint32_t a = z * side + x;
      for (uint32_t vertex :
           {a, a + side, a + 1, a + 1, a + side, a + side + 1})
        cloth.elements.push_back(vertex);
    }
  cloth.mass = 0.1f;
  cloth.radius = 0.005f;
  cloth.contactGap = 0.01f;
  cloth.young = 1.0e4f;
  cloth.thickness = 0.01f;
  cloth.elasticDamping = 0.01f;
  cloth.elastic2d = PhPhysicsDeformableElastic2d::Both;
  snapshot.deformables.push_back(cloth);
  return snapshot;
}

// The surface of a box, moved by a cage of nodes rather than by its vertices.
PhPhysicsSceneSnapshot makeShellSnapshot() {
  auto snapshot = makeClothSnapshot();
  auto &shell = snapshot.deformables[0];
  shell.worldTransform.setPosition({0.0f, 0.8f, 0.0f});
  shell.vertices.clear();
  shell.elements.clear();
  constexpr int cuts = 4;
  std::map<std::array<int, 3>, uint32_t> seen;
  const auto vertexAt = [&](const std::array<int, 3> &place) {
    const auto [entry, added] =
        seen.emplace(place, static_cast<uint32_t>(shell.vertices.size()));
    if (added)
      shell.vertices.push_back({0.1f * static_cast<float>(place[0]) - 0.2f,
                                0.1f * static_cast<float>(place[1]) - 0.2f,
                                0.1f * static_cast<float>(place[2]) - 0.2f});
    return entry->second;
  };
  for (int axis = 0; axis < 3; ++axis)
    for (const int face : {0, cuts})
      for (int u = 0; u < cuts; ++u)
        for (int v = 0; v < cuts; ++v) {
          const auto corner = [&](int du, int dv) {
            std::array<int, 3> place{};
            place[axis] = face;
            place[(axis + 1) % 3] = u + du;
            place[(axis + 2) % 3] = v + dv;
            return vertexAt(place);
          };
          // Wound to face outwards on either side.
          const std::array quad{corner(0, 0), corner(1, 0), corner(1, 1),
                                corner(0, 1)};
          for (const int i : face ? std::array{0, 1, 2, 0, 2, 3}
                                  : std::array{0, 2, 1, 0, 3, 2})
            shell.elements.push_back(quad[static_cast<size_t>(i)]);
        }
  shell.dof = PhPhysicsDeformableDof::Trilinear;
  return snapshot;
}
// The lowest vertex after half a second; NaN where the world would not compile
// or lost the deformable.
float lowestVertex(const PhPhysicsSceneSnapshot &snapshot) {
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  world->syncFromScene(snapshot);
  for (int i = 0; i < 30; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack out;
  world->writeBack(out);
  if (out.deformables.size() != 1 || out.deformables[0].worldVertices.empty())
    return std::numeric_limits<float>::quiet_NaN();
  float lowest = std::numeric_limits<float>::infinity();
  for (const auto &vertex : out.deformables[0].worldVertices)
    lowest = std::min(lowest, vertex.y());
  return lowest;
}

} // namespace

TEST(PhantomMujocoWorldTest, CapstanFrictionHoldsTheHeavierWeight) {
  // (1.5 - 1) / (1.5 + 1) g for half a second.
  EXPECT_NEAR(dropOf(makeCordSnapshot(0.0f), "right"), 0.245f, 0.03f);
  EXPECT_NEAR(dropOf(makeCordSnapshot(0.5f), "right"), 0.0f, 0.03f);
}

// MuJoCo refuses a world for where its capstan friction is, so it goes and the
// world stays.
TEST(PhantomMujocoWorldTest, CapstanFrictionMujocoRefusesIsLeftOut) {
  auto atTheEnd = makeCordSnapshot(0.5f);
  atTheEnd.tendons[0].attachments.front().capstanFriction = 0.5f;
  EXPECT_NEAR(dropOf(atTheEnd, "right"), 0.245f, 0.03f);

  auto pastAPulley = makeCordSnapshot(0.5f);
  pastAPulley.tendons[0].attachments[2].pulleyDivisor = 1.0f;
  EXPECT_TRUE(std::isfinite(dropOf(pastAPulley, "right")));

  auto slack = makeCordSnapshot(0.5f);
  slack.tendons[0].stiffness = 0.0f;
  EXPECT_TRUE(std::isfinite(dropOf(slack, "right")));
}

// IPC contact beside a solver, an integrator or a flag it does not run with is
// a fatal error in MuJoCo, which ends the process.
TEST(PhantomMujocoWorldTest, IntersectionFreeContactOutranksTheSettings) {
  auto snapshot = makeClothSnapshot();
  snapshot.deformables[0].intersectionFreeContact = true;
  snapshot.deformables[0].adhesion = 10.0f;
  snapshot.deformables[0].adhesionSide = PhPhysicsDeformableSide::Back;
  for (int integrator = 0; integrator <= mjINT_DISCRETE; ++integrator) {
    SCOPED_TRACE(integrator);
    auto settings = std::make_shared<PhMujocoSettingsResource>();
    settings->setIntegrator(integrator);
    settings->setSolver(mjSOL_PGS);
    settings->setNoslipIterations(4);
    settings->setEnableFlags(mjENBL_FWDINV | mjENBL_SLEEP);
    snapshot.world.settings = settings;
    EXPECT_NEAR(lowestVertex(snapshot), 0.505f, 0.02f);
  }
}

TEST(PhantomMujocoWorldTest, DeformablesMujocoNoLongerCompilesAreFitted) {
  auto quadratic = makeShellSnapshot();
  quadratic.deformables[0].dof = PhPhysicsDeformableDof::Quadratic;
  EXPECT_TRUE(std::isfinite(lowestVertex(quadratic)));

  auto strain = makeShellSnapshot();
  strain.deformables[0].equality = PhPhysicsDeformableEquality::Strain;
  EXPECT_TRUE(std::isfinite(lowestVertex(strain)));

  auto sheared = makeClothSnapshot();
  sheared.deformables[0].shear = 1.0e3f;
  EXPECT_TRUE(std::isfinite(lowestVertex(sheared)));

  // A volume of free vertices has no intersection-free contact.
  auto volume = makeClothSnapshot();
  auto &tetrahedron = volume.deformables[0];
  tetrahedron.dimension = 3;
  tetrahedron.elastic2d = PhPhysicsDeformableElastic2d::None;
  tetrahedron.vertices = {{0.0f, 0.0f, 0.0f},
                          {0.2f, 0.0f, 0.0f},
                          {0.0f, 0.2f, 0.0f},
                          {0.0f, 0.0f, 0.2f}};
  tetrahedron.elements = {0, 1, 2, 3};
  tetrahedron.intersectionFreeContact = true;
  EXPECT_TRUE(std::isfinite(lowestVertex(volume)));
}

namespace {

// As the scene does: where the bodies have got to goes back into what it tells.
void tell(PhPhysicsSceneSnapshot &snapshot, const PhPhysicsWriteBack &back) {
  for (auto &body : snapshot.bodies) {
    const auto *said = findBody(back, body.bodyId);
    if (!said || body.motion != PhPhysicsBodyMotion::Dynamic)
      continue;
    body.worldTransform.setPosition(said->worldTransform.position());
    body.worldTransform.setRotation(said->worldTransform.rotation());
    body.linearVelocity = said->linearVelocity;
    body.angularVelocity = said->angularVelocity;
  }
}

PhPhysicsWriteBack stepTold(PhPhysicsWorld &world,
                            PhPhysicsSceneSnapshot &snapshot) {
  world.syncFromScene(snapshot);
  world.step(1.0 / 60.0);
  PhPhysicsWriteBack back;
  world.writeBack(back);
  tell(snapshot, back);
  return back;
}

void addBox(PhPhysicsSceneSnapshot &snapshot, const std::string &id,
            const PhVector3f &position, const PhVector3f &half,
            PhPhysicsBodyMotion motion = PhPhysicsBodyMotion::Dynamic) {
  PhCollisionShapeDesc shape;
  shape.shapeId = id + "-shape";
  shape.type = PhCollisionShapeType::Box;
  shape.halfExtents = half;
  snapshot.shapes.push_back(shape);
  PhPhysicsColliderDesc collider;
  collider.colliderId = id + "-collider";
  collider.nodeId = id + "-node";
  collider.bodyId = id;
  collider.shapeId = shape.shapeId;
  collider.materialId = "mat";
  snapshot.colliders.push_back(collider);
  PhPhysicsBodyDesc body;
  body.bodyId = id;
  body.nodeId = collider.nodeId;
  body.motion = motion;
  body.mass = 1.0f;
  body.worldTransform.setPosition(position);
  snapshot.bodies.push_back(body);
}

// The first body, a box, in another size, as the scene tells of it.
void resize(PhPhysicsSceneSnapshot &snapshot, const PhVector3f &half) {
  auto &shape = snapshot.shapes[0];
  shape.halfExtents = half;
  shape.shapeId = "box@" + std::to_string(half.x()) + "," +
                  std::to_string(half.y()) + "," + std::to_string(half.z());
  snapshot.colliders[0].shapeId = shape.shapeId;
}

std::shared_ptr<PhMesh3d> makeBoxMesh(const PhVector3f &halfExtents) {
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

// An arm of one metre along x from a hinge in the air.
void addArm(PhPhysicsSceneSnapshot &snapshot) {
  addBox(snapshot, "anchor", {0.0f, 10.0f, 0.0f}, {0.05f, 0.05f, 0.05f},
         PhPhysicsBodyMotion::Static);
  addBox(snapshot, "arm", {1.0f, 10.0f, 0.0f}, {0.1f, 0.1f, 0.1f});
  PhPhysicsJointDesc hinge;
  hinge.jointId = "hinge";
  hinge.bodyId = "arm";
  hinge.connectedBodyId = "anchor";
  hinge.type = PhPhysicsJointType::Hinge;
  hinge.anchor = {-1.0f, 0.0f, 0.0f};
  hinge.axis = {0.0f, 0.0f, 1.0f};
  snapshot.joints.push_back(hinge);
}

// One that hangs and swings, rather than keep its shape.
PhPhysicsDeformableDesc makeLimpCloth() {
  auto cloth = makeClothSnapshot().deformables[0];
  cloth.young = 0.0f;
  cloth.elastic2d = PhPhysicsDeformableElastic2d::None;
  cloth.equality = PhPhysicsDeformableEquality::Edge;
  return cloth;
}

// A cloth in the air, by two of its corners.
void addHungCloth(PhPhysicsSceneSnapshot &snapshot) {
  auto cloth = makeLimpCloth();
  cloth.worldTransform.setPosition({0.0f, 10.0f, 0.0f});
  cloth.fixedVertices = {0, 4};
  snapshot.deformables.push_back(cloth);
}

PhPhysicsSceneSnapshot makeGroundSnapshot() {
  auto snapshot = makeFallingBoxSnapshot();
  snapshot.bodies[0].worldTransform.setPosition({-30.0f, 0.5f, 0.0f});
  addBox(snapshot, "ground", {0.0f, -0.5f, 0.0f}, {80.0f, 0.5f, 80.0f},
         PhPhysicsBodyMotion::Static);
  return snapshot;
}

enum class Change { Grows, GrowsOnAJoint, GrowsAsMesh, IsAdded };

} // namespace

// The scene changes a thing far from the others while they move. Whether the
// model takes that as it is or has to be compiled again, they go on.
TEST(PhantomMujocoWorldTest, WhatChangesLeavesTheOthersAsTheyAre) {
  const auto flying = [](PhPhysicsSceneSnapshot &snapshot) {
    addBox(snapshot, "arm", {0.0f, 40.0f, 0.0f}, {0.2f, 0.4f, 0.3f});
    snapshot.bodies.back().linearVelocity = {1.0f, 3.0f, 0.0f};
    snapshot.bodies.back().angularVelocity = {1.0f, 2.0f, 0.5f};
  };
  const auto limited = [](PhPhysicsSceneSnapshot &snapshot) {
    addArm(snapshot);
    snapshot.joints.back().lowerLimit = -0.5f;
    snapshot.joints.back().upperLimit = 0.5f;
  };
  const auto servo = [](PhPhysicsSceneSnapshot &snapshot) {
    addArm(snapshot);
    PhPhysicsActuatorDesc actuator;
    actuator.actuatorId = "servo";
    actuator.targetId = "hinge";
    actuator.type = PhPhysicsActuatorType::Position;
    actuator.gain = 200.0f;
    actuator.damping = 20.0f;
    actuator.forceMin = -60.0f;
    actuator.forceMax = 60.0f;
    actuator.control = 0.5f;
    snapshot.actuators.push_back(actuator);
  };
  const std::vector<
      std::pair<const char *, std::function<void(PhPhysicsSceneSnapshot &)>>>
      others{{"flying", flying},
             {"swinging", addArm},
             {"limited", limited},
             {"servo", servo},
             {"cloth", addHungCloth}};
  PhMujocoProvider provider;
  for (const auto &[name, add] : others)
    for (const Change change : {Change::Grows, Change::GrowsOnAJoint,
                                Change::GrowsAsMesh, Change::IsAdded}) {
      SCOPED_TRACE(name);
      SCOPED_TRACE(static_cast<int>(change));
      const auto run = [&](bool changes) {
        auto snapshot = makeGroundSnapshot();
        if (change == Change::GrowsAsMesh) {
          auto &shape = snapshot.shapes[0];
          shape.type = PhCollisionShapeType::ConvexHull;
          shape.mesh = makeBoxMesh(shape.halfExtents);
        }
        if (change == Change::GrowsOnAJoint) {
          PhPhysicsJointDesc slider;
          slider.jointId = "slider";
          slider.bodyId = "body";
          slider.connectedBodyId = "ground";
          slider.type = PhPhysicsJointType::Slider;
          snapshot.joints.push_back(slider);
        }
        add(snapshot);
        auto world = provider.createWorld(snapshot.world);
        world->rebuild(snapshot);
        std::vector<PhVector3f> path;
        for (int i = 0; i < 120; ++i) {
          if (changes && change == Change::IsAdded) {
            if (i == 40)
              addBox(snapshot, "new", {-40.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
          } else if (changes && i >= 40 && i < 60) {
            const float half = 0.5f + 0.025f * static_cast<float>(i - 39);
            resize(snapshot, {half, half, half});
            if (change == Change::GrowsAsMesh)
              snapshot.shapes[0].mesh = makeBoxMesh({half, half, half});
          }
          const auto back = stepTold(*world, snapshot);
          if (!back.deformables.empty())
            path.push_back(back.deformables[0].worldVertices.back());
          else if (const auto *arm = findBody(back, "arm"))
            path.push_back(arm->worldTransform.position());
        }
        return path;
      };
      const auto still = run(false), changed = run(true);
      ASSERT_EQ(still.size(), 120u);
      ASSERT_EQ(changed.size(), 120u);
      EXPECT_GT((still[39] - still[0]).norm(), 0.05f) << "it moves";
      for (size_t i = 0; i < still.size(); ++i)
        ASSERT_LT((still[i] - changed[i]).norm(), 2e-3f) << i;
    }
}

// It falls and turns as one that was that large from the beginning.
TEST(PhantomMujocoWorldTest, AnotherSizeIsAsHeavyToTurn) {
  for (const int kind : {0, 1, 2, 3}) {
    SCOPED_TRACE(kind);
    auto small = makeFallingBoxSnapshot();
    addBox(small, "ground", {0.0f, -0.5f, 0.0f}, {40.0f, 0.5f, 40.0f},
           PhPhysicsBodyMotion::Static);
    small.bodies[0].worldTransform.setRotation(
        PhQuaternionf(PhVector3f(0.6f, 0.0f, 0.8f), 0.5f));
    small.bodies[0].angularVelocity = {0.5f, 1.0f, 0.0f};
    if (kind == 1) { // off its centre, and one of two
      PhCollisionShapeDesc ball;
      ball.shapeId = "ball";
      ball.type = PhCollisionShapeType::Sphere;
      ball.radius = 0.3f;
      small.shapes.push_back(ball);
      auto collider = small.colliders[0];
      collider.colliderId = "second";
      collider.shapeId = "ball";
      collider.localTransform.setPosition({0.7f, 0.2f, 0.0f});
      small.colliders.push_back(collider);
    }
    if (kind == 2) { // in a medium
      small.world.fluidDensity = 1.2f;
      small.bodies[0].fluidModel = PhPhysicsFluidModel::Aerodynamic;
    }
    if (kind == 3) { // on a joint
      PhPhysicsJointDesc hinge;
      hinge.jointId = "hinge";
      hinge.bodyId = "body";
      hinge.connectedBodyId = "ground";
      hinge.type = PhPhysicsJointType::Hinge;
      hinge.anchor = {-0.5f, 0.0f, 0.0f};
      hinge.axis = {0.0f, 0.0f, 1.0f};
      small.joints.push_back(hinge);
    }
    auto large = small;
    resize(large, {0.4f, 1.0f, 0.2f});
    PhMujocoProvider provider;
    auto changed = provider.createWorld(small.world);
    changed->rebuild(small);
    changed->syncFromScene(large);
    // It turns about another middle now, and goes as fast as it did.
    PhPhysicsWriteBack before;
    changed->writeBack(before);
    tell(large, before);
    auto made = provider.createWorld(large.world);
    made->rebuild(large);
    for (int i = 0; i < 50; ++i) {
      changed->step(1.0 / 60.0);
      made->step(1.0 / 60.0);
    }
    PhPhysicsWriteBack one, two;
    changed->writeBack(one);
    made->writeBack(two);
    ASSERT_NE(findBody(one, "body"), nullptr);
    ASSERT_NE(findBody(two, "body"), nullptr);
    const auto &a = findBody(one, "body")->worldTransform;
    const auto &b = findBody(two, "body")->worldTransform;
    EXPECT_LT((a.position() - b.position()).norm(), 2e-3f);
    EXPECT_GT(std::abs(a.rotation().dot(b.rotation())), 0.99999f);
    // It has turned by then: a wrong inertia would show.
    EXPECT_LT(
        std::abs(a.rotation().dot(small.bodies[0].worldTransform.rotation())),
        0.999f);
  }
}

// What has come to rest on a thing comes down when that gets lower, asleep or
// not, and up when it grows.
TEST(PhantomMujocoWorldTest, WhatRestsOnABodyFollowsItsSize) {
  for (const auto motion :
       {PhPhysicsBodyMotion::Static, PhPhysicsBodyMotion::Dynamic})
    for (const bool sleeps : {false, true}) {
      SCOPED_TRACE(static_cast<int>(motion));
      SCOPED_TRACE(sleeps);
      auto snapshot = makeFallingBoxSnapshot();
      snapshot.bodies[0].motion = motion;
      snapshot.bodies[0].worldTransform.setPosition({0.0f, 0.5f, 0.0f});
      addBox(snapshot, "ground", {0.0f, -0.5f, 0.0f}, {40.0f, 0.5f, 40.0f},
             PhPhysicsBodyMotion::Static);
      addBox(snapshot, "upper", {0.0f, 1.25f, 0.0f}, {0.25f, 0.25f, 0.25f});
      if (sleeps) {
        auto settings = std::make_shared<PhMujocoSettingsResource>();
        settings->setEnableFlags(mjENBL_SLEEP);
        snapshot.world.settings = settings;
      }
      PhMujocoProvider provider;
      auto world = provider.createWorld(snapshot.world);
      world->rebuild(snapshot);
      const auto heightAfter = [&](int steps) {
        PhPhysicsWriteBack back;
        for (int i = 0; i < steps; ++i)
          back = stepTold(*world, snapshot);
        const auto *upper = findBody(back, "upper");
        return upper ? upper->worldTransform.position().y() : -1000.0f;
      };
      EXPECT_NEAR(heightAfter(180), 1.25f, 0.02f);
      resize(snapshot, {0.5f, 0.2f, 0.5f});
      // One that lies on the ground has its middle lower by then.
      const float top = motion == PhPhysicsBodyMotion::Static ? 0.7f : 0.4f;
      EXPECT_NEAR(heightAfter(180), top + 0.25f, 0.02f);
      for (int i = 1; i <= 30; ++i) {
        resize(snapshot, {0.5f, 0.2f + 0.01f * static_cast<float>(i), 0.5f});
        heightAfter(1);
      }
      EXPECT_NEAR(heightAfter(180), 1.25f, 0.02f);
    }
}

// What the scene has put elsewhere is there, though the model is another.
TEST(PhantomMujocoWorldTest, AMovedBodyIsWhereTheScenePutIt) {
  auto snapshot = makeGroundSnapshot();
  addBox(snapshot, "moved", {0.0f, 40.0f, 0.0f}, {0.2f, 0.2f, 0.2f});
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 30; ++i)
    stepTold(*world, snapshot);
  for (auto &body : snapshot.bodies)
    if (body.bodyId == "moved") {
      body.worldTransform.setPosition({5.0f, 20.0f, 0.0f});
      body.linearVelocity = {0.0f, 0.0f, 0.0f};
    }
  addBox(snapshot, "new", {-40.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
  const auto back = stepTold(*world, snapshot);
  ASSERT_NE(findBody(back, "moved"), nullptr);
  const auto position = findBody(back, "moved")->worldTransform.position();
  EXPECT_NEAR(position.x(), 5.0f, 1e-3f);
  EXPECT_NEAR(position.y(), 20.0f, 0.01f);
}

// rebuild() is play beginning: nothing of what was goes on.
TEST(PhantomMujocoWorldTest, ARebuildStartsAfresh) {
  auto snapshot = makeGroundSnapshot();
  addArm(snapshot);
  addHungCloth(snapshot);
  const auto start = snapshot;
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  const auto first = stepTold(*world, snapshot);
  for (int i = 0; i < 40; ++i)
    stepTold(*world, snapshot);
  auto again = start;
  world->rebuild(again);
  const auto second = stepTold(*world, again);
  ASSERT_NE(findBody(second, "arm"), nullptr);
  EXPECT_LT((findBody(first, "arm")->worldTransform.position() -
             findBody(second, "arm")->worldTransform.position())
                .norm(),
            1e-5f);
  ASSERT_EQ(second.deformables.size(), 1u);
  EXPECT_LT((first.deformables[0].worldVertices.back() -
             second.deformables[0].worldVertices.back())
                .norm(),
            1e-5f);
}

// Two arms whose ends a joint holds together: a loop, which MuJoCo closes with
// a constraint that goes by where the bodies are as it compiles.
TEST(PhantomMujocoWorldTest, ALoopStaysClosedAsTheModelIsCompiledAgain) {
  for (const auto type : {PhPhysicsJointType::Fixed, PhPhysicsJointType::Ball})
    for (const bool closesInPlay : {false, true}) {
      SCOPED_TRACE(static_cast<int>(type));
      SCOPED_TRACE(closesInPlay);
      auto snapshot = makeGroundSnapshot();
      addArm(snapshot);
      addBox(snapshot, "anchor2", {0.0f, 10.0f, 3.0f}, {0.05f, 0.05f, 0.05f},
             PhPhysicsBodyMotion::Static);
      addBox(snapshot, "arm2", {1.0f, 10.0f, 3.0f}, {0.1f, 0.1f, 0.1f});
      auto hinge = snapshot.joints[0];
      hinge.jointId = "hinge2";
      hinge.bodyId = "arm2";
      hinge.connectedBodyId = "anchor2";
      snapshot.joints.push_back(hinge);
      PhPhysicsJointDesc loop;
      loop.jointId = "loop";
      loop.bodyId = "arm2";
      loop.connectedBodyId = "arm";
      loop.type = type;
      loop.anchor = {0.0f, 0.0f, -1.5f};
      if (!closesInPlay)
        snapshot.joints.push_back(loop);
      PhMujocoProvider provider;
      const auto run = [&](bool changes) {
        auto told = snapshot;
        auto world = provider.createWorld(told.world);
        world->rebuild(told);
        std::vector<PhVector3f> path;
        for (int i = 0; i < 120; ++i) {
          if (changes && i == 30)
            addBox(told, "new", {-40.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
          if (closesInPlay && changes && i == 30)
            told.joints.push_back(loop);
          const auto back = stepTold(*world, told);
          for (const char *id : {"arm", "arm2"})
            if (const auto *arm = findBody(back, id))
              path.push_back(arm->worldTransform.position());
        }
        return path;
      };
      const auto still = run(false), changed = run(true);
      ASSERT_EQ(still.size(), 240u);
      ASSERT_EQ(changed.size(), 240u);
      for (size_t i = 0; i < still.size(); ++i)
        ASSERT_LT((still[i] - changed[i]).norm(), 0.01f) << i;
    }
}

// A cloth on a moving thing stays on it, as it is.
TEST(PhantomMujocoWorldTest, APinnedClothGoesOnWithItsBody) {
  auto snapshot = makeGroundSnapshot();
  addArm(snapshot);
  auto cloth = makeLimpCloth();
  cloth.worldTransform.setPosition({1.2f, 9.8f, 0.0f});
  for (const uint32_t vertex : {0u, 4u}) {
    PhPhysicsDeformablePin pin;
    pin.vertex = vertex;
    pin.bodyId = "arm";
    pin.localAnchor = cloth.vertices[vertex] + PhVector3f(0.2f, -0.2f, 0.0f);
    cloth.pins.push_back(pin);
  }
  snapshot.deformables.push_back(cloth);
  PhMujocoProvider provider;
  const auto run = [&](bool changes) {
    auto told = snapshot;
    auto world = provider.createWorld(told.world);
    world->rebuild(told);
    std::vector<PhVector3f> path;
    for (int i = 0; i < 90; ++i) {
      if (changes && i == 30)
        addBox(told, "new", {-40.0f, 0.5f, 0.0f}, {0.5f, 0.5f, 0.5f});
      const auto back = stepTold(*world, told);
      if (!back.deformables.empty())
        for (const size_t vertex : {size_t{0}, size_t{24}})
          path.push_back(back.deformables[0].worldVertices[vertex]);
    }
    return path;
  };
  const auto still = run(false), changed = run(true);
  ASSERT_EQ(still.size(), 180u);
  ASSERT_EQ(changed.size(), 180u);
  EXPECT_GT((still[60] - still[0]).norm(), 0.5f) << "it moves";
  for (size_t i = 0; i < still.size(); ++i)
    ASSERT_LT((still[i] - changed[i]).norm(), 0.01f) << i;
}

// One that grows costs what it is, not what all there is does.
TEST(PhantomMujocoWorldTest, GrowingCompilesNothingOfTheRest) {
  auto snapshot = makeGroundSnapshot();
  for (int i = 0; i < 200; ++i)
    addBox(snapshot, "other" + std::to_string(i),
           {2.0f * static_cast<float>(i % 20), 0.5f,
            2.0f * static_cast<float>(i / 20)},
           {0.5f, 0.5f, 0.5f});
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  const auto median = [](const auto &call) {
    std::vector<double> times;
    for (int i = 0; i < 9; ++i) {
      const auto start = std::chrono::steady_clock::now();
      call(i);
      times.push_back(std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - start)
                          .count());
    }
    std::ranges::sort(times);
    return times[times.size() / 2];
  };
  const double whole = median([&](int) { world->rebuild(snapshot); });
  const double one = median([&](int i) {
    const float half = 0.51f + 0.01f * static_cast<float>(i);
    resize(snapshot, {half, half, half});
    world->syncFromScene(snapshot);
  });
  EXPECT_LT(one, whole / 3.0);
}

// MuJoCo takes another integrator where there is air, which once compared
// every degree of freedom with every other.
TEST(PhantomMujocoWorldTest, AStepInAirGrowsWithTheBodiesNotTheirSquare) {
  PhMujocoProvider provider;
  const auto stepTime = [&](int bodies) {
    auto snapshot = makeFallingBoxSnapshot();
    snapshot.world.fluidDensity = 1.2f;
    for (int i = 0; i < bodies; ++i)
      addBox(snapshot, "box" + std::to_string(i),
             {2.0f * static_cast<float>(i % 30), 50.0f,
              2.0f * static_cast<float>(1 + i / 30)},
             {0.5f, 0.5f, 0.5f});
    auto world = provider.createWorld(snapshot.world);
    world->rebuild(snapshot);
    // The fastest: what else the machine does only makes a step longer.
    double fastest = std::numeric_limits<double>::infinity();
    for (int i = 0; i < 9; ++i) {
      const auto start = std::chrono::steady_clock::now();
      world->step(1.0 / 60.0);
      fastest = std::min(fastest, std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - start)
                                      .count());
    }
    return fastest;
  };
  // Sixteen times the bodies: about as many times the work, and not 256.
  const double few = stepTime(100), many = stepTime(1600);
  EXPECT_LT(many, few * 50.0) << few << " ms for the few";
}
