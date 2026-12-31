#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <core/PhRef.hpp>
#include <physics/PhPhysicsProvider.hpp>
#include <render/PhHeightField.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhDeformableComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhTendonComponent3d.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

class TestPhysicsWorld : public PhPhysicsWorld {
public:
  void rebuild(const PhPhysicsSceneSnapshot &snapshot) override {
    lastSnapshot = snapshot;
    ++rebuildCount;
  }

  void syncFromScene(const PhPhysicsSceneSnapshot &snapshot) override {
    lastSnapshot = snapshot;
    ++syncCount;
  }

  void step(double fixedDt) override { lastDt = fixedDt; }

  void writeBack(PhPhysicsWriteBack &out) override { out = pendingWriteBack; }

  PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &) override {
    return {};
  }

  std::vector<PhPhysicsContactEvent> drainContactEvents() override {
    return {};
  }

  int rebuildCount = 0;
  int syncCount = 0;
  double lastDt = 0.0;
  PhPhysicsSceneSnapshot lastSnapshot;
  PhPhysicsWriteBack pendingWriteBack;
};

class TestPhysicsProvider : public PhPhysicsProvider {
public:
  explicit TestPhysicsProvider(std::string providerName)
      : providerName(std::move(providerName)) {}

  std::string name() const override { return providerName; }

  PhPhysicsCapabilities capabilities() const override {
    PhPhysicsCapabilities caps;
    caps.add(PhPhysicsFeature::RigidBodies)
        .add(PhPhysicsFeature::Joints)
        .add(PhPhysicsFeature::Raycasts);
    return caps;
  }

  std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &) override {
    return std::make_unique<TestPhysicsWorld>();
  }

  std::string providerName;
};

} // namespace

TEST(PhPhysicsTypesTest, ResolvesAuthoredAndStabilitySubstepsUniformly) {
  PhPhysicsWorldDesc world;
  world.substeps = 3;
  EXPECT_EQ(phPhysicsSubstepCount(world, 1.0 / 60.0), 9);
  world.substeps = 12;
  EXPECT_EQ(phPhysicsSubstepCount(world, 1.0 / 60.0), 12);
  world.substeps = 0;
  EXPECT_EQ(phPhysicsSubstepCount(world, 0.001), 1);
}

TEST(PhPhysicsTypesTest, CombinesPortableMaterialValuesByMultiplication) {
  EXPECT_FLOAT_EQ(phPhysicsCombineMaterialValue(0.5f, 0.4f, 10.0f), 0.2f);
  EXPECT_FLOAT_EQ(phPhysicsCombineMaterialValue(0.8f, 0.5f, 1.0f), 0.4f);
  EXPECT_FLOAT_EQ(phPhysicsCombineMaterialValue(-1.0f, 0.5f, 1.0f), 0.0f);
  EXPECT_FLOAT_EQ(phPhysicsCombineMaterialValue(2.0f, 2.0f, 1.0f), 1.0f);
}

TEST(PhPhysicsTypesTest, AerodynamicFluidDependsOnOrientationAndGeneratesLift) {
  PhPhysicsWorldDesc world;
  world.gravity.setZero();
  world.fluidDensity = 1.225f;
  PhPhysicsBodyDesc body;
  body.fluidModel = PhPhysicsFluidModel::Aerodynamic;
  body.kuttaLift = 0.0f;
  body.magnusLift = 0.0f;
  const PhVector3f cardSemiaxes{0.047f, 0.032f, 0.00035f};
  const auto edgewise =
      phPhysicsFluidForces(body, world, cardSemiaxes, PhQuaternionf::Identity(),
                           {1.0f, 0.0f, 0.0f}, PhVector3f::Zero());
  const auto broadside =
      phPhysicsFluidForces(body, world, cardSemiaxes, PhQuaternionf::Identity(),
                           {0.0f, 0.0f, 1.0f}, PhVector3f::Zero());
  EXPECT_GT(std::abs(broadside.force.z()), 1.5f * std::abs(edgewise.force.x()));

  body.bluntDrag = 0.0f;
  body.slenderDrag = 0.0f;
  body.angularDrag = 0.0f;
  body.magnusLift = 1.0f;
  const auto magnus =
      phPhysicsFluidForces(body, world, cardSemiaxes, PhQuaternionf::Identity(),
                           {1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
  EXPECT_LT(magnus.force.z(), -1.0e-7f);
  EXPECT_NEAR(magnus.force.dot(PhVector3f::UnitX()), 0.0f, 1.0e-8f);
}

TEST(PhPhysicsTypesTest, BuoyancyCanBeDisabledIndependentlyOfFluidDrag) {
  PhPhysicsWorldDesc world;
  world.gravity = {0.0f, -9.80665f, 0.0f};
  world.fluidDensity = 1.204f;
  PhPhysicsBodyDesc body;
  body.fluidModel = PhPhysicsFluidModel::Aerodynamic;
  const PhVector3f semiaxes{0.1f, 0.15f, 0.1f};

  const auto buoyant =
      phPhysicsFluidForces(body, world, semiaxes, PhQuaternionf::Identity(),
                           PhVector3f::Zero(), PhVector3f::Zero());
  EXPECT_GT(buoyant.force.y(), 0.0f);

  body.buoyancyScale = 0.0f;
  const auto dragOnly =
      phPhysicsFluidForces(body, world, semiaxes, PhQuaternionf::Identity(),
                           PhVector3f::Zero(), PhVector3f::Zero());
  EXPECT_NEAR(dragOnly.force.norm(), 0.0f, 1.0e-8f);
}

TEST(PhPhysicsTypesTest, AmbientFluidVelocityUsesRelativeMotion) {
  PhPhysicsWorldDesc world;
  world.gravity.setZero();
  world.fluidDensity = 1.225f;
  world.fluidVelocity = {2.0f, 0.0f, 0.0f};

  PhPhysicsBodyDesc body;
  body.fluidModel = PhPhysicsFluidModel::Drag;
  body.buoyancyScale = 0.0f;
  const PhVector3f semiaxes{0.1f, 0.1f, 0.1f};

  const auto stationary =
      phPhysicsFluidForces(body, world, semiaxes, PhQuaternionf::Identity(),
                           PhVector3f::Zero(), PhVector3f::Zero());
  EXPECT_GT(stationary.force.x(), 0.0f);

  const auto matching =
      phPhysicsFluidForces(body, world, semiaxes, PhQuaternionf::Identity(),
                           world.fluidVelocity, PhVector3f::Zero());
  EXPECT_NEAR(matching.force.norm(), 0.0f, 1.0e-8f);
}

TEST(PhPhysicsTypesTest, ExtractsOnlyBoundaryFacesFromTetrahedra) {
  PhPhysicsDeformableDesc deformable;
  deformable.dimension = 3;
  deformable.vertices = {{0.0f, 0.0f, 0.0f},
                         {1.0f, 0.0f, 0.0f},
                         {0.0f, 1.0f, 0.0f},
                         {0.0f, 0.0f, 1.0f},
                         {0.0f, 0.0f, -1.0f}};
  deformable.elements = {0, 1, 2, 3, 0, 2, 1, 4};

  const auto surface = phPhysicsDeformableSurfaceTriangles(deformable);
  ASSERT_EQ(surface.size(), 18u);
  for (size_t i = 0; i < surface.size(); i += 3) {
    std::array<uint32_t, 3> face{surface[i], surface[i + 1], surface[i + 2]};
    std::sort(face.begin(), face.end());
    EXPECT_NE(face, (std::array<uint32_t, 3>{0, 1, 2}));
  }
}

TEST(PhPhysicsProviders, TheFirstIsTheDefaultUntilAnotherIsNamed) {
  PhProviderServer providers;
  providers.add(std::make_shared<TestPhysicsProvider>("test-a"));
  providers.add(std::make_shared<TestPhysicsProvider>("test-b"));

  EXPECT_NE(providers.find<PhPhysicsProvider>("test-a"), nullptr);
  EXPECT_NE(providers.find<PhPhysicsProvider>("test-b"), nullptr);
  ASSERT_NE(providers.choose<PhPhysicsProvider>({}), nullptr);
  EXPECT_EQ(providers.choose<PhPhysicsProvider>({})->name(), "test-a");

  providers.setDefault(std::string(PhPhysicsProvider::kKind), "test-b");
  EXPECT_EQ(providers.choose<PhPhysicsProvider>({})->name(), "test-b");

  // The default going leaves the first again.
  providers.remove(PhPhysicsProvider::kKind, "test-b");
  ASSERT_NE(providers.choose<PhPhysicsProvider>({}), nullptr);
  EXPECT_EQ(providers.choose<PhPhysicsProvider>({})->name(), "test-a");

  providers.finalize();
}

TEST(PhPhysicsScene3dTest, BuildsSnapshotFromPhysicsComponents) {
  PhScene3d scene;
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("test");
  world->setGravity({0.0f, -3.0f, 0.0f});
  world->setSubsteps(4);
  scene.createNode("World")->addComponent(world);

  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Box);
  shape->setHalfExtents({1.0f, 2.0f, 3.0f});

  auto material = std::make_shared<PhPhysicsMaterialResource>();
  material->setContactDimensions(1);
  material->setFriction(0.25f);
  material->setRestitution(0.5f);
  material->setDensity(2.0f);

  auto nodeOwned = std::make_unique<PhNode3d>("Body");
  auto *node = nodeOwned.get();
  node->transform().setPosition({1.0f, 2.0f, 3.0f});

  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  body->setMass(5.0f);
  body->setLinearVelocity({1.0f, 0.0f, 0.0f});
  body->setLockFlags(phPhysicsLockBit(PhPhysicsLockFlag::RotationZ));
  body->setContinuousCollision(true);
  body->setSleepEnabled(false);
  body->setFluidModel(PhPhysicsFluidModel::Aerodynamic);
  body->setBuoyancyScale(0.25f);
  body->setKuttaLift(2.0f);

  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(shape);
  collider->setMaterial(material);
  collider->setTrigger(true);
  collider->setLayer(2);
  collider->setMask(7);

  node->addComponent(body);
  node->addComponent(collider);
  scene.rootNode()->addChild(std::move(nodeOwned));

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();

  EXPECT_EQ(snapshot.world.sceneId, scene.id());
  EXPECT_EQ(snapshot.world.gravity, PhVector3f(0.0f, -3.0f, 0.0f));
  EXPECT_EQ(snapshot.world.substeps, 4);
  ASSERT_EQ(snapshot.bodies.size(), 1u);
  ASSERT_EQ(snapshot.colliders.size(), 1u);
  ASSERT_EQ(snapshot.shapes.size(), 1u);
  ASSERT_EQ(snapshot.materials.size(), 1u);

  EXPECT_EQ(snapshot.bodies[0].bodyId, body->id());
  EXPECT_EQ(snapshot.bodies[0].nodeId, node->id());
  EXPECT_EQ(snapshot.bodies[0].motion, PhPhysicsBodyMotion::Dynamic);
  EXPECT_FLOAT_EQ(snapshot.bodies[0].mass, 5.0f);
  EXPECT_EQ(snapshot.bodies[0].lockFlags,
            phPhysicsLockBit(PhPhysicsLockFlag::RotationZ));
  EXPECT_TRUE(snapshot.bodies[0].continuousCollision);
  EXPECT_FALSE(snapshot.bodies[0].sleepEnabled);
  EXPECT_EQ(snapshot.bodies[0].fluidModel, PhPhysicsFluidModel::Aerodynamic);
  EXPECT_FLOAT_EQ(snapshot.bodies[0].buoyancyScale, 0.25f);
  EXPECT_FLOAT_EQ(snapshot.bodies[0].kuttaLift, 2.0f);
  EXPECT_EQ(snapshot.colliders[0].bodyId, body->id());
  EXPECT_EQ(snapshot.colliders[0].shapeId, shape->id());
  EXPECT_EQ(snapshot.colliders[0].materialId, material->id());
  EXPECT_TRUE(snapshot.colliders[0].trigger);
  EXPECT_EQ(snapshot.colliders[0].layer, 2u);
  EXPECT_EQ(snapshot.colliders[0].mask, 7u);
  EXPECT_EQ(snapshot.shapes[0].halfExtents, PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_EQ(snapshot.materials[0].contactDimensions, 1);
  EXPECT_FLOAT_EQ(snapshot.materials[0].friction, 0.25f);
}

// Which Particle Forces move a body, and by what there is of them where its
// mass is.
TEST(PhPhysicsScene3dTest, TheForcesOfItsMaskPullABody) {
  using F = PhParticleForce;
  using Kind = PhParticleForceKind;
  PhScene3d scene;
  scene.createNode("World")->addComponent(
      std::make_shared<PhPhysicsWorldComponent3d>());
  const auto force = [&](Kind kind, float strength, uint32_t group,
                         const PhVector3f &position) {
    PhNode3d *node = scene.createNode("Force");
    node->transform().setPosition(position);
    auto made = std::make_shared<PhParticleForceComponent3d>();
    made->change(&F::kind, kind, "kind");
    made->change(&F::strength, strength, "strength");
    made->change(&F::area, PhFalloffArea::Everywhere, "area");
    made->change(&F::grip, 3.0f, "grip");
    made->setGroup(group);
    node->addComponent(made);
    return made;
  };
  force(Kind::Attract, 5.0f, 1, {0.0f, 0.0f, 0.0f});
  const auto wind = force(Kind::Wind, 2.0f, 2, {0.0f, 0.0f, 0.0f});
  force(Kind::Kill, 1.0f, 1, {0.0f, 0.0f, 0.0f});

  PhNode3d *node = scene.createNode("Body");
  node->transform().setPosition({0.0f, 0.0f, 4.0f});
  // A quarter round: its own x is the world's -z.
  node->transform().setRotation(PhQuaternionf(Eigen::Quaternionf(
      Eigen::AngleAxisf(float(EIGEN_PI) / 2.0f, Eigen::Vector3f::UnitY()))));
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  body->setCenterOfMass({4.0f, 3.0f, 0.0f});
  node->addComponent(body);
  scene.load();
  const auto pull = [&] {
    const PhPhysicsSceneSnapshot told = scene.buildPhysicsSnapshot();
    EXPECT_EQ(told.bodies.size(), 1u);
    return told.bodies.empty() ? PhPhysicsPull{} : told.bodies[0].pull;
  };
  const auto expectNear = [](const PhVector3f &got, const PhVector3f &wanted) {
    EXPECT_LT((got - wanted).norm(), 1e-3f)
        << got.x() << " " << got.y() << " " << got.z();
  };
  // None unless it is asked for: a scene from before does as it did.
  EXPECT_EQ(body->forceMask(), 0u);
  EXPECT_FALSE(pull().isAny());
  body->setForceMask(1);
  expectNear(pull().push, {0.0f, -5.0f, 0.0f});
  EXPECT_EQ(pull().grip, 0.0f);
  body->setForceMask(2);
  expectNear(pull().push, {0.0f, 0.0f, 0.0f});
  EXPECT_FLOAT_EQ(pull().grip, 3.0f);
  expectNear(pull().blow, {0.0f, 6.0f, 0.0f});
  body->setForceMask(~0u);
  expectNear(pull().push, {0.0f, -5.0f, 0.0f});
  expectNear(pull().blow, {0.0f, 6.0f, 0.0f});
  wind->setEnabled(false);
  EXPECT_EQ(pull().grip, 0.0f);
  body->setMotionType(PhPhysicsBodyMotion::Kinematic);
  EXPECT_FALSE(pull().isAny());
}

TEST(PhPhysicsScene3dTest, ForcesPullEachPartOfASoftBodyWhereItIs) {
  PhScene3d scene;
  scene.createNode("World")->addComponent(
      std::make_shared<PhPhysicsWorldComponent3d>());
  PhNode3d *at = scene.createNode("Force");
  auto force = std::make_shared<PhParticleForceComponent3d>();
  force->change(&PhParticleForce::kind, PhParticleForceKind::Attract, "kind");
  force->change(&PhParticleForce::strength, 5.0f, "strength");
  force->change(&PhParticleForce::area, PhFalloffArea::Everywhere, "area");
  force->setGroup(1);
  at->addComponent(force);

  PhNode3d *node = scene.createNode("Cloth");
  node->transform().setPosition({0.0f, 0.0f, 4.0f});
  node->transform().setScale({2.0f, 1.0f, 1.0f});
  auto cloth = std::make_shared<PhDeformableComponent3d>();
  cloth->setVertices(
      {{-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 3.0f, 0.0f}});
  cloth->setElements({0, 1, 2});
  node->addComponent(cloth);
  scene.load();
  const auto pulls = [&] {
    const PhPhysicsSceneSnapshot told = scene.buildPhysicsSnapshot();
    EXPECT_EQ(told.deformables.size(), 1u);
    return told.deformables.empty() ? std::vector<PhPhysicsPull>{}
                                    : told.deformables[0].pulls;
  };
  const auto expectTowards = [&](const std::vector<PhVector3f> &places) {
    const auto got = pulls();
    ASSERT_EQ(got.size(), places.size());
    for (size_t i = 0; i < places.size(); ++i)
      EXPECT_LT((got[i].push + 5.0f * places[i].normalized()).norm(), 1e-3f)
          << i;
  };
  // None unless it is asked for.
  EXPECT_EQ(cloth->forceMask(), 0u);
  EXPECT_TRUE(pulls().empty());
  cloth->setForceMask(1);
  expectTowards({{-2.0f, 0.0f, 4.0f}, {2.0f, 0.0f, 4.0f}, {0.0f, 3.0f, 4.0f}});
  // Where the simulation has them, not where they began.
  const std::vector<PhVector3f> now{
      {-3.0f, 1.0f, 2.0f}, {4.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 6.0f}};
  cloth->applyWorldVertices(now);
  expectTowards(now);
  // Of another group.
  cloth->setForceMask(2);
  for (const PhPhysicsPull &pull : pulls())
    EXPECT_FALSE(pull.isAny());
}

// What pulls one side of a body more than the other turns it: by how far it
// reaches, and in the world however it lies.
TEST(PhPhysicsScene3dTest, ForcesTurnABodyByWhatPullsItsSides) {
  using F = PhParticleForce;
  using Kind = PhParticleForceKind;
  PhScene3d scene;
  scene.createNode("World")->addComponent(
      std::make_shared<PhPhysicsWorldComponent3d>());
  PhNode3d *at = scene.createNode("Force");
  auto force = std::make_shared<PhParticleForceComponent3d>();
  force->change(&F::strength, 3.0f, "strength");
  force->change(&F::grip, 2.0f, "grip");
  force->change(&F::area, PhFalloffArea::Everywhere, "area");
  at->addComponent(force);
  PhNode3d *node = scene.createNode("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  body->setForceMask(1);
  node->addComponent(body);
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Box);
  shape->setHalfExtents({0.6f, 0.6f, 0.6f});
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(PhRef<PhCollisionShapeResource>(shape));
  node->addComponent(collider);
  scene.load();
  const auto turn = [&] {
    const auto told = scene.buildPhysicsSnapshot();
    return told.bodies.empty() ? PhVector3f(9.0f, 9.0f, 9.0f)
                               : told.bodies[0].pull.turn;
  };
  const auto expectNear = [](const PhVector3f &got, const PhVector3f &wanted,
                             float by = 1e-3f) {
    EXPECT_LT((got - wanted).norm(), by)
        << got.x() << " " << got.y() << " " << got.z();
  };

  // In the middle of a vortex its sides are pulled round alike: at so far out
  // as they are in the mean, `strength` over that.
  force->change(&F::kind, Kind::Vortex, "kind");
  const float out = 0.6f / std::sqrt(3.0f);
  expectNear(turn(), {0.0f, 3.0f / out, 0.0f}, 0.01f);
  // Beside it, there is still a little of that: half of what the way it goes
  // round leaves over.
  node->transform().setPosition({30.0f, 0.0f, 0.0f});
  expectNear(turn(), {0.0f, 0.5f * 3.0f / 30.0f, 0.0f}, 1e-3f);
  // The vortex lies on its side, and the body some odd way.
  node->transform().setPosition({0.0f, 0.0f, 0.0f});
  at->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitZ(), float(EIGEN_PI) * -0.5f));
  expectNear(turn(), {3.0f / out, 0.0f, 0.0f}, 0.01f);

  // A wind that blows all of it alike does not, however it goes by.
  force->change(&F::kind, Kind::Wind, "kind");
  body->setLinearVelocity({4.0f, 1.0f, -2.0f});
  expectNear(turn(), PhVector3f::Zero());
  // One that has more and more of it over 10 m does: a rod across it, and not
  // one along it.
  at->transform().setRotation(PhQuaternionf());
  body->setLinearVelocity(PhVector3f::Zero());
  force->change(&F::area, PhFalloffArea::Linear, "area");
  force->change(&F::falloff, 1.0f, "falloff");
  force->change(&F::direction, PhFalloffAxis::X, "direction");
  PhAnimationChannel even;
  even.insertKey({0.0, 0.0, PhKeyInterp::Linear});
  even.insertKey({1.0, 1.0, PhKeyInterp::Linear});
  force->setFalloffCurve(even);
  force->setLength(10.0f);
  shape->setHalfExtents({0.8f, 1e-4f, 1e-4f});
  // 2 a second of 3 m/s, a tenth more with each metre along x; all of that
  // turns the rod.
  expectNear(turn(), {0.0f, 0.0f, 0.6f}, 0.01f);
  shape->setHalfExtents({1e-4f, 0.8f, 1e-4f});
  expectNear(turn(), PhVector3f::Zero(), 0.01f);
  // A cube has half of it.
  shape->setHalfExtents({0.8f, 0.8f, 0.8f});
  expectNear(turn(), {0.0f, 0.0f, 0.3f}, 0.01f);
  // One that collides with nothing has no sides.
  collider->setEnabled(false);
  expectNear(turn(), PhVector3f::Zero());
}

TEST(PhPhysicsTypes, WhatPullsABodyDoesNotGoByHowLongAStepIs) {
  PhPhysicsPull pull;
  pull.push = {1.0f, 0.0f, 0.0f};
  EXPECT_FLOAT_EQ(phPhysicsPulled(pull, {9.0f, 9.0f, 9.0f}, 0.01).x(), 1.0f);
  pull.grip = 4.0f;
  pull.blow = {0.0f, 8.0f, 0.0f};
  for (const int steps : {1, 7, 100}) {
    PhVector3f velocity(3.0f, 0.0f, -2.0f);
    const double seconds = 0.5 / steps;
    for (int i = 0; i < steps; ++i)
      velocity += phPhysicsPulled(pull, velocity, seconds) *
                  static_cast<float>(seconds);
    const float left = std::exp(-2.0f);
    EXPECT_NEAR(velocity.x(), 0.25f + 2.75f * left, 1e-4f) << steps;
    EXPECT_NEAR(velocity.y(), 2.0f - 2.0f * left, 1e-4f) << steps;
    EXPECT_NEAR(velocity.z(), -2.0f * left, 1e-4f) << steps;
  }
  // Too little to wake it for.
  pull = {};
  pull.push = {5e-4f, 0.0f, 0.0f};
  EXPECT_EQ(phPhysicsPulled(pull, {}, 0.01), PhVector3f::Zero());
}

// The ground goes to the physics with its shape. A picture as large is the same
// world with other heights; anything else is another.
TEST(PhPhysicsScene3dTest, TheGroundGoesWithItsShape) {
  PhScene3d scene;
  scene.createNode("World")->addComponent(
      std::make_shared<PhPhysicsWorldComponent3d>());
  const auto showing = [](int size, float bright) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(PhImage::createSolid(
        size, size, PhColor(bright, bright, bright, 1.0f)));
    return PhRef<PhTextureResource>(texture);
  };
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::HeightField);
  shape->setHalfExtents({3.0f, 0.0f, 2.0f});
  shape->setHeight(4.0f);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(shape);
  auto node = std::make_unique<PhNode3d>("Ground");
  node->addComponent(std::make_shared<PhRigidBodyComponent3d>());
  node->addComponent(collider);
  scene.rootNode()->addChild(std::move(node));

  const auto told = [&] {
    const auto snapshot = scene.buildPhysicsSnapshot();
    EXPECT_EQ(snapshot.shapes.size(), 1u);
    return snapshot.shapes.at(0);
  };
  EXPECT_FALSE(told().heights);
  EXPECT_EQ(phPhysicsGroundKey(told()), 0u);

  shape->setHeightMap(showing(8, 1.0f));
  const auto white = told();
  ASSERT_TRUE(white.heights);
  EXPECT_NEAR(white.heights->at(1.0f, -1.5f), 2.0f, 1e-5f);
  EXPECT_NEAR(white.heights->range.x(), -2.0f, 1e-5f);
  EXPECT_NEAR(white.heights->range.y(), 2.0f, 1e-5f);
  EXPECT_EQ(told().heights, white.heights) << "read once";

  shape->setHeightMap(showing(8, 0.0f));
  const auto black = told();
  ASSERT_TRUE(black.heights);
  EXPECT_NEAR(black.heights->at(1.0f, -1.5f), -2.0f, 1e-5f);
  EXPECT_EQ(phPhysicsGroundKey(black), phPhysicsGroundKey(white));
  for (const float height : {4.0f, -0.7f, 13.3f})
    for (const float middle : {0.0f, 0.3f, 0.5f, 1.0f}) {
      const auto keyOf = [&](int bright) {
        PhCollisionShapeDesc desc;
        desc.heights = PhHeightField::read(
            *PhImage::createSolid(4, 4,
                                  PhColor(bright / 255.0f, bright / 255.0f,
                                          bright / 255.0f, 1.0f)),
            {1.0f, 1.0f}, height, middle, 513);
        return phPhysicsGroundKey(desc);
      };
      for (int bright = 1; bright < 256; ++bright)
        ASSERT_EQ(keyOf(bright), keyOf(0))
            << bright << " of " << height << " about " << middle;
    }
  shape->setHeightMap(showing(9, 0.0f));
  EXPECT_NE(phPhysicsGroundKey(told()), phPhysicsGroundKey(white));
  shape->setHeightMap(showing(8, 0.0f));
  shape->setHeight(5.0f);
  EXPECT_NE(phPhysicsGroundKey(told()), phPhysicsGroundKey(white));
}

// A collider on a child of its body (a geom node under a body, e.g. an imported
// static ground/ramp) resolves to that body and states its transform in the
// body's frame. Editing the child's transform therefore moves the collision
// shape -- the body's own transform stays untouched.
TEST(PhPhysicsScene3dTest, ChildColliderResolvesToBodyAndFollowsItsNode) {
  PhScene3d scene;
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("test");
  scene.rootNode()->addComponent(world);

  auto *bodyNode = scene.rootNode()->createChild("Static");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Static);
  bodyNode->addComponent(body);

  auto *geomNode = bodyNode->createChild("Geom");
  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Box);
  shape->setHalfExtents({0.4f, 0.2f, 0.03f});
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(shape);
  geomNode->addComponent(collider);

  // Rotate the geom node a quarter turn about +Y (as a gizmo edit would).
  constexpr float kSqrt1_2 = 0.70710678118654752440f;
  geomNode->transform().setPosition({0.3f, 0.0f, 0.0f});
  geomNode->transform().setRotation({kSqrt1_2, 0.0f, kSqrt1_2, 0.0f});

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.colliders.size(), 1u);

  // The collider is owned by the ancestor body, not by its own node.
  EXPECT_EQ(snapshot.colliders[0].bodyId, body->id());

  // Its body-relative transform is the geom node's edit (the body node is at
  // the origin), so collision follows the edit instead of staying put.
  const PhTransformf &local = snapshot.colliders[0].localTransform;
  EXPECT_NEAR(local.position().x(), 0.3f, 1e-5f);
  EXPECT_NEAR(std::abs(local.rotation().y()), kSqrt1_2, 1e-5f);
  EXPECT_NEAR(local.rotation().x(), 0.0f, 1e-5f);
  EXPECT_NEAR(local.rotation().z(), 0.0f, 1e-5f);
}

TEST(PhPhysicsScene3dTest, AppliesPhysicsWriteBackByNodeId) {
  PhScene3d scene;
  auto nodeOwned = std::make_unique<PhNode3d>("Body");
  auto *node = nodeOwned.get();
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  node->addComponent(body);
  scene.rootNode()->addChild(std::move(nodeOwned));

  PhPhysicsBodyWriteBack bodyWriteBack;
  bodyWriteBack.bodyId = body->id();
  bodyWriteBack.nodeId = node->id();
  bodyWriteBack.localTransform.setPosition({3.0f, 4.0f, 5.0f});
  bodyWriteBack.linearVelocity = {0.0f, 2.0f, 0.0f};
  bodyWriteBack.angularVelocity = {0.0f, 0.0f, 3.0f};
  bodyWriteBack.hasTransform = true;
  bodyWriteBack.hasVelocity = true;

  PhPhysicsWriteBack writeBack;
  writeBack.bodies.push_back(bodyWriteBack);
  scene.applyPhysicsWriteBack(writeBack);

  EXPECT_EQ(node->transform().position(), PhVector3f(3.0f, 4.0f, 5.0f));
  EXPECT_EQ(body->linearVelocity(), PhVector3f(0.0f, 2.0f, 0.0f));
  EXPECT_EQ(body->angularVelocity(), PhVector3f(0.0f, 0.0f, 3.0f));
}

TEST(PhPhysicsScene3dTest, WorldsPartitionBodiesAndNeverMix) {
  // Two independent worlds in one scene: each snapshot must contain only its
  // own bodies, since a solver cannot resolve contacts against bodies it does
  // not know about.
  PhScene3d scene;
  auto *earthNode = scene.createNode("Earth");
  auto earth = std::make_shared<PhPhysicsWorldComponent3d>();
  earth->setGravity({0.0f, -9.8f, 0.0f});
  earthNode->addComponent(earth);
  auto *earthBody = earthNode->createChild("EarthBody");
  earthBody->addComponent(std::make_shared<PhRigidBodyComponent3d>());

  auto *moonNode = scene.createNode("Moon");
  auto moon = std::make_shared<PhPhysicsWorldComponent3d>();
  moon->setGravity({0.0f, -1.6f, 0.0f});
  moonNode->addComponent(moon);
  auto *moonBody = moonNode->createChild("MoonBody");
  moonBody->addComponent(std::make_shared<PhRigidBodyComponent3d>());

  // A body outside both falls to the scene default, which is the first world.
  auto *loose = scene.createNode("Loose");
  loose->addComponent(std::make_shared<PhRigidBodyComponent3d>());

  const auto worlds = scene.physicsWorlds();
  ASSERT_EQ(worlds.size(), 2u);

  const auto earthSnap = scene.buildPhysicsSnapshot(earth.get());
  const auto moonSnap = scene.buildPhysicsSnapshot(moon.get());
  EXPECT_NEAR(earthSnap.world.gravity.y(), -9.8f, 1e-5f);
  EXPECT_NEAR(moonSnap.world.gravity.y(), -1.6f, 1e-5f);

  auto nodeIds = [](const PhPhysicsSceneSnapshot &s) {
    std::vector<std::string> ids;
    for (const auto &b : s.bodies)
      ids.push_back(b.nodeId);
    return ids;
  };
  const auto earthIds = nodeIds(earthSnap);
  const auto moonIds = nodeIds(moonSnap);

  EXPECT_EQ(moonIds, std::vector<std::string>{moonBody->id()});
  EXPECT_EQ(earthIds.size(), 2u); // its own body plus the unowned one
  EXPECT_NE(std::find(earthIds.begin(), earthIds.end(), earthBody->id()),
            earthIds.end());
  EXPECT_NE(std::find(earthIds.begin(), earthIds.end(), loose->id()),
            earthIds.end());
}

TEST(PhPhysicsScene3dTest, SceneWithoutAWorldDoesNotSimulate) {
  PhScene3d scene;
  auto *node = scene.createNode("Body");
  node->addComponent(std::make_shared<PhRigidBodyComponent3d>());

  EXPECT_TRUE(scene.physicsWorlds().empty());
  EXPECT_TRUE(scene.buildPhysicsSnapshot().bodies.empty());
}

TEST(PhPhysicsScene3dTest, DirectoryCarriesProviderChoicesForThePanel) {
  // The property panel reads the directory, not the live object, so choices
  // from a PhMeta::OptionsMethod have to be resolved into the snapshot --
  // otherwise the provider field degrades to a free-text box. The component
  // asks the engine-wide server, so a local one would not be seen -- which is
  // the whole point of the field being dynamic.
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<TestPhysicsProvider>("test-a"));
  PhEngine::instance().registerSubsystem(std::move(providers));

  PhScene3d scene;
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  auto *node = scene.createNode("World");
  node->addComponent(world);

  const auto directory = buildSceneObjectDirectory(scene);
  const auto *entry = directory.findObject(world->id());
  ASSERT_NE(entry, nullptr);
  const auto it = entry->propertyOptions.find("providerName");
  ASSERT_NE(it, entry->propertyOptions.end())
      << "providerName carries no choices";
  // "\n<name>" -> a blank choice (follow the engine default) then the backend,
  // with no trailing separator that would render as a second blank.
  EXPECT_EQ(it->second, "\ntest-a");

  // Tear the subsystem down here; leaving it to static destruction crashes.
  PhEngine::instance().finalize();
}

namespace {

// Bodies only -- the shape of a backend that has no constraint solver.
class BodiesOnlyProvider : public PhPhysicsProvider {
public:
  std::string name() const override { return "bodies-only"; }
  PhPhysicsCapabilities capabilities() const override {
    PhPhysicsCapabilities caps;
    caps.add(PhPhysicsFeature::RigidBodies);
    return caps;
  }
  std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &) override {
    auto world = std::make_unique<TestPhysicsWorld>();
    last = world.get();
    return world;
  }
  TestPhysicsWorld *last = nullptr;
};

} // namespace

TEST(PhPhysicsRuntimeTest, UnsupportedConstraintsAreDroppedNotHandedOver) {
  auto provider = std::make_shared<BodiesOnlyProvider>();
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(provider);
  PhEngine::instance().registerSubsystem(std::move(providers));

  auto scene = std::make_shared<PhScene3d>();
  auto *root = scene->createNode("World");
  root->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());

  auto *bodyNode = root->createChild("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setLockFlags(phPhysicsLockBit(PhPhysicsLockFlag::PositionX));
  body->setContinuousCollision(true);
  bodyNode->addComponent(body);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setSurfaceLinearVelocity({1.0f, 0.0f, 0.0f});
  collider->setSurfaceAngularVelocity({0.0f, 1.0f, 0.0f});
  bodyNode->addComponent(collider);
  auto *otherNode = root->createChild("Other");
  auto otherBody = std::make_shared<PhRigidBodyComponent3d>();
  otherNode->addComponent(otherBody);

  auto joint = std::make_shared<PhJointComponent3d>();
  joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(otherBody.get()));
  bodyNode->addComponent(joint);
  auto tendon = std::make_shared<PhTendonComponent3d>();
  tendon->setAttachments(
      {{bodyNode->getComponent<PhRigidBodyComponent3d>()->id(), {}},
       {otherBody->id(), {}}});
  tendon->setMaxLength(1.0f);
  root->addComponent(tendon);

  ASSERT_FALSE(scene->buildPhysicsSnapshot().joints.empty());
  ASSERT_FALSE(scene->buildPhysicsSnapshot().tendons.empty());

  PhSceneRuntime runtime(scene);
  runtime.start();
  runtime.stepOnce();

  // The bodies still reach the backend; the constraints it cannot solve do not,
  // rather than being silently ignored deeper down.
  ASSERT_NE(provider->last, nullptr);
  EXPECT_FALSE(provider->last->lastSnapshot.bodies.empty());
  EXPECT_TRUE(provider->last->lastSnapshot.joints.empty());
  EXPECT_TRUE(provider->last->lastSnapshot.tendons.empty());
  const auto &submittedBody = provider->last->lastSnapshot.bodies.front();
  EXPECT_EQ(submittedBody.lockFlags, 0u);
  EXPECT_FALSE(submittedBody.continuousCollision);
  ASSERT_EQ(provider->last->lastSnapshot.colliders.size(), 1u);
  EXPECT_TRUE(provider->last->lastSnapshot.colliders.front()
                  .surfaceLinearVelocity.isZero());
  EXPECT_TRUE(provider->last->lastSnapshot.colliders.front()
                  .surfaceAngularVelocity.isZero());

  runtime.stop();
  PhEngine::instance().finalize();
}

namespace {
class CountingScene3d : public PhScene3d {
public:
  int updateCount() const { return _updateCount; }

protected:
  void onSceneUpdate(double deltaTime) override {
    ++_updateCount;
    PhScene3d::onSceneUpdate(deltaTime);
  }

private:
  int _updateCount = 0;
};

// A world that reports the dynamic body sinking, so the running loop's async
// solve visibly reaches the scene. syncFromScene/step/writeBack run off-thread.
class SinkingWorld : public PhPhysicsWorld {
public:
  explicit SinkingWorld(bool uneven = false) : _uneven(uneven) {}

  void rebuild(const PhPhysicsSceneSnapshot &s) override { capture(s); }
  void syncFromScene(const PhPhysicsSceneSnapshot &s) override { capture(s); }
  void step(double) override {
    if (_uneven)
      std::this_thread::sleep_for(
          std::chrono::milliseconds((_stepCount++ % 3) == 0 ? 18 : 1));
    _y -= 0.05f;
  }
  void writeBack(PhPhysicsWriteBack &out) override {
    if (_nodeId.empty())
      return;
    PhPhysicsBodyWriteBack b;
    b.nodeId = _nodeId;
    b.bodyId = _bodyId;
    b.hasTransform = true;
    b.transformIsWorld = true;
    b.worldTransform.setPosition({0.0f, _y, 0.0f});
    out.bodies.push_back(b);
  }
  PhPhysicsRaycastResult raycast(const PhPhysicsRaycastQuery &) override {
    return {};
  }
  std::vector<PhPhysicsContactEvent> drainContactEvents() override {
    return {};
  }

private:
  void capture(const PhPhysicsSceneSnapshot &s) {
    if (!s.bodies.empty()) {
      _nodeId = s.bodies[0].nodeId;
      _bodyId = s.bodies[0].bodyId;
    }
  }
  std::string _nodeId, _bodyId;
  float _y = 5.0f;
  bool _uneven = false;
  int _stepCount = 0;
};

class SinkingProvider : public PhPhysicsProvider {
public:
  explicit SinkingProvider(bool uneven = false) : _uneven(uneven) {}

  std::string name() const override { return "sinking"; }
  PhPhysicsCapabilities capabilities() const override {
    return PhPhysicsCapabilities{}.add(PhPhysicsFeature::RigidBodies);
  }
  std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &) override {
    return std::make_unique<SinkingWorld>(_uneven);
  }

private:
  bool _uneven = false;
};
} // namespace

// The running loop solves physics off the runtime thread and applies the result
// a frame later; driving it must advance the body and stop without hanging.
TEST(PhPhysicsRuntimeTest, AsyncRunningLoopAdvancesAndStopsCleanly) {
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<SinkingProvider>());
  PhEngine::instance().registerSubsystem(std::move(providers));

  auto scene = std::make_shared<PhScene3d>();
  auto *root = scene->createNode("World");
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("sinking");
  root->addComponent(world);
  auto *bodyNode = root->createChild("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  bodyNode->addComponent(body);
  bodyNode->transform().setPosition({0.0f, 5.0f, 0.0f});

  PhSceneRuntime runtime(scene);
  runtime.start();
  for (int i = 0; i < 40; ++i) {
    runtime.update(); // running -> tickSimulation(async): launch / consume
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }

  // The off-thread solve reached the scene (body sank below its start).
  EXPECT_LT(bodyNode->transform().position().y(), 5.0f);

  runtime.stop(); // clears the world; the in-flight future must be awaited, not
                  // leaked or use-after-freed -- reaching here means it did.
  PhEngine::instance().finalize();
}

// What comes to a Kill is off while the scene plays, and there again when it
// stops.
TEST(PhPhysicsRuntimeTest, AKillEndsWhatComesToItUntilTheSceneStops) {
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<TestPhysicsProvider>("test"));
  PhEngine::instance().registerSubsystem(std::move(providers));
  auto scene = std::make_shared<PhScene3d>();
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("test");
  scene->createNode("World")->addComponent(world);
  auto kill = std::make_shared<PhParticleForceComponent3d>();
  kill->change(&PhParticleForce::kind, PhParticleForceKind::Kill, "kind");
  kill->setRadius(1.0f);
  scene->createNode("Kill")->addComponent(kill);
  const auto add = [&](const char *name, float x, uint32_t mask) {
    PhNode3d *node = scene->createNode(name);
    node->transform().setPosition({x, 0.0f, 0.0f});
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(PhPhysicsBodyMotion::Dynamic);
    body->setForceMask(mask);
    node->addComponent(body);
    return node;
  };
  PhNode3d *in = add("In", 0.9f, 1), *out = add("Out", 1.1f, 1),
           *other = add("Other", 0.0f, 2);
  PhNode3d *sheet = scene->createNode("Cloth");
  sheet->transform().setPosition({0.0f, 0.5f, 0.0f});
  auto cloth = std::make_shared<PhDeformableComponent3d>();
  cloth->setVertices(
      {{-3.0f, 0.0f, 0.0f}, {3.0f, 0.0f, 0.0f}, {0.0f, 0.3f, 0.0f}});
  cloth->setElements({0, 1, 2});
  cloth->setForceMask(1);
  sheet->addComponent(cloth);
  scene->load();

  PhSceneRuntime runtime(scene);
  runtime.start();
  runtime.stepOnce();
  EXPECT_FALSE(in->isActive());
  EXPECT_FALSE(sheet->isActive()) << "by its middle";
  EXPECT_TRUE(out->isActive());
  EXPECT_TRUE(other->isActive()) << "of another group";
  EXPECT_EQ(scene->buildPhysicsSnapshot().bodies.size(), 2u);
  // Round it, it keeps in what is there.
  kill->change(&PhParticleForce::outside, true, "outside");
  runtime.stepOnce();
  EXPECT_FALSE(out->isActive());
  EXPECT_TRUE(other->isActive());
  runtime.stop();
  EXPECT_TRUE(in->isActive());
  EXPECT_TRUE(out->isActive());
  EXPECT_TRUE(sheet->isActive());
  // Asking what there is ends nothing.
  scene->buildPhysicsSnapshot();
  EXPECT_TRUE(in->isActive());
  PhEngine::instance().finalize();
}

TEST(PhPhysicsRuntimeTest, UnevenAsyncResultsNeverMovePresentationBackward) {
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<SinkingProvider>(true));
  PhEngine::instance().registerSubsystem(std::move(providers));

  auto scene = std::make_shared<PhScene3d>();
  auto *root = scene->createNode("World");
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("sinking");
  root->addComponent(world);
  auto *bodyNode = root->createChild("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  bodyNode->addComponent(body);
  bodyNode->transform().setPosition({0.0f, 5.0f, 0.0f});

  PhSceneRuntime runtime(scene);
  runtime.start();
  float previousY = bodyNode->transform().position().y();
  for (int i = 0; i < 120; ++i) {
    runtime.update();
    const float y = bodyNode->transform().position().y();
    EXPECT_LE(y, previousY + 1e-5f);
    previousY = y;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  EXPECT_LT(previousY, 4.9f);

  runtime.stop();
  PhEngine::instance().finalize();
}

TEST(PhPhysicsRuntimeTest, SceneTimeWaitsForAnInFlightPhysicsTick) {
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<SinkingProvider>(true));
  PhEngine::instance().registerSubsystem(std::move(providers));

  auto scene = std::make_shared<CountingScene3d>();
  auto *root = scene->createNode("World");
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("sinking");
  root->addComponent(world);
  auto *bodyNode = root->createChild("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  bodyNode->addComponent(body);

  PhSceneRuntime runtime(scene);
  runtime.start();
  runtime.update();
  ASSERT_EQ(scene->updateCount(), 1);
  for (int i = 0; i < 5; ++i)
    runtime.update();
  EXPECT_EQ(scene->updateCount(), 1);

  // Polled, not one sleep past the 18 ms solve: a hosted macOS VM's sleeps end
  // tens of milliseconds late. Each update advances the scene at most once.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (scene->updateCount() < 2 &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
    runtime.update();
  }
  EXPECT_EQ(scene->updateCount(), 2);

  runtime.stop();
  PhEngine::instance().finalize();
}

// Repeated play/stop must not leak or hang: each stop clears the world while an
// off-thread solve may be in flight, and each start rebuilds it. Looping it
// stresses that teardown/rebuild path.
TEST(PhPhysicsRuntimeTest, RepeatedPlayStopStaysClean) {
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<SinkingProvider>());
  PhEngine::instance().registerSubsystem(std::move(providers));

  auto scene = std::make_shared<PhScene3d>();
  auto *root = scene->createNode("World");
  auto world = std::make_shared<PhPhysicsWorldComponent3d>();
  world->setProviderName("sinking");
  root->addComponent(world);
  auto *bodyNode = root->createChild("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  bodyNode->addComponent(body);

  PhSceneRuntime runtime(scene);
  for (int cycle = 0; cycle < 20; ++cycle) {
    runtime.start();
    for (int i = 0; i < 5; ++i) {
      runtime.update();
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    runtime.stop(); // clears the world; a pending solve must be awaited, not
                    // leaked
  }
  // Reaching here without hanging or crashing is the assertion.
  SUCCEED();
  PhEngine::instance().finalize();
}

TEST(PhPhysicsScene3dTest, DirectoryFlagsObjectsTheBackendCannotSimulate) {
  // The panel greys these out, so the judgement has to be made here, where the
  // object's world -- and therefore its backend -- is known.
  auto providers = std::make_unique<PhProviderServer>();
  providers->add(std::make_shared<BodiesOnlyProvider>());
  PhEngine::instance().registerSubsystem(std::move(providers));

  PhScene3d scene;
  auto *root = scene.createNode("World");
  root->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());

  auto tendon = std::make_shared<PhTendonComponent3d>();
  root->addComponent(tendon);
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  root->createChild("Body")->addComponent(body);

  const auto directory = buildSceneObjectDirectory(scene);
  const auto *tendonEntry = directory.findObject(tendon->id());
  const auto *bodyEntry = directory.findObject(body->id());
  ASSERT_NE(tendonEntry, nullptr);
  ASSERT_NE(bodyEntry, nullptr);

  EXPECT_EQ(tendonEntry->unsupportedFeature, "tendons");
  // Rigid bodies are supported, so nothing is flagged.
  EXPECT_TRUE(bodyEntry->unsupportedFeature.empty());
  ASSERT_EQ(bodyEntry->unsupportedProperties.size(), 5u);
  EXPECT_EQ(bodyEntry->unsupportedProperties.at("lockFlags"), "axis locks");
  EXPECT_EQ(bodyEntry->unsupportedProperties.at("continuousCollision"),
            "continuous collision");
  EXPECT_EQ(bodyEntry->unsupportedProperties.at("sleepEnabled"), "sleeping");
  EXPECT_EQ(bodyEntry->unsupportedProperties.at("startAsleep"), "sleeping");
  EXPECT_EQ(bodyEntry->unsupportedProperties.at("forceMask"),
            "forces on bodies");

  PhEngine::instance().finalize();
}

// A soft body's shape is drawn in place of the mesh its node's mesh
// component holds, which stays the one it was given (and is what is saved).
TEST(PhDeformableComponent3d, DrawsItsShapeAndLeavesTheMeshItWasGiven) {
  PhNode3d node("Cloth");
  auto mesh = std::make_shared<PhMeshComponent3d>();
  auto given = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f));
  mesh->setMesh(PhRef<PhMesh3dResource>(given));
  node.addComponent(mesh);
  auto body = std::make_shared<PhDeformableComponent3d>();
  PhDeformableComponent3d *cloth = body.get();
  node.addComponent(body);
  cloth->setDimension(2);
  cloth->setVertices({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
  cloth->setElements({0, 1, 2, 1, 3, 2});

  ASSERT_NE(cloth->deformedMesh(), nullptr);
  EXPECT_EQ(mesh->mesh().get(), given.get()) << "the given mesh stays";
  EXPECT_EQ(mesh->drawnMesh(), cloth->deformedMesh());
  cloth->setEnabled(false);
  EXPECT_EQ(mesh->drawnMesh(), given.get());
}

namespace {

// Each triangle's corners, in turn.
std::vector<PhMesh3d::Vertex> cornersOf(const PhMesh3d &mesh) {
  const std::span indices(
      reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
      mesh.indexCount());
  std::vector<PhMesh3d::Vertex> corners;
  for (const uint32_t index : indices)
    corners.push_back(mesh.vertices()[index]);
  return corners;
}

void expectAt(const PhMesh3d::Vertex &vertex, const PhVector3f &position,
              const PhVector3f &normal) {
  EXPECT_LT((vertex.position - position).norm(), 1e-5f)
      << vertex.position.transpose() << " is not " << position.transpose();
  EXPECT_LT((vertex.normal - normal).norm(), 1e-5f)
      << vertex.normal.transpose() << " is not " << normal.transpose();
}

} // namespace

// Two sides with edges between them, wherever its points go; one that comes to
// rest is not drawn anew.
TEST(PhDeformableComponent3d, AClothIsDrawnWhereItsPointsAre) {
  PhNode3d node("Cloth");
  node.transform().setPosition({5.0f, 0.0f, 0.0f});
  auto cloth = std::make_shared<PhDeformableComponent3d>();
  node.addComponent(cloth);
  cloth->setDimension(2);
  cloth->setRadius(0.1f);
  cloth->setVertices({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
  cloth->setElements({0, 1, 2, 1, 3, 2});
  const PhMesh3dResource *drawn = cloth->deformedMesh();
  ASSERT_NE(drawn, nullptr);
  const PhVector3f z = PhVector3f::UnitZ();
  {
    const auto mesh = drawn->mesh();
    EXPECT_EQ(mesh->vertexCount(), 8u);
    const auto corners = cornersOf(*mesh);
    ASSERT_EQ(corners.size(), 2u * 6 + 4u * 6);
    expectAt(corners[1], {1.0f, 0.0f, 0.1f}, z);
    expectAt(corners[4], {1.0f, 0.0f, -0.1f}, -z);
  }

  // Turned over by the simulation, which has it in the world.
  const std::vector<PhVector3f> turned{
      {5, 0, 0}, {5, 0, -1}, {5, 1, 0}, {5, 1, -1}};
  uint64_t version = drawn->version();
  cloth->applyWorldVertices(turned);
  ASSERT_EQ(cloth->deformedMesh(), drawn);
  EXPECT_NE(std::exchange(version, drawn->version()), drawn->version());
  expectAt(cornersOf(*drawn->mesh())[1], {0.1f, 0.0f, -1.0f},
           PhVector3f::UnitX());
  cloth->applyWorldVertices(turned);
  EXPECT_EQ(cloth->deformedMesh()->version(), version);

  // As many triangles, of other points.
  cloth->setElements({0, 1, 3, 0, 3, 2});
  expectAt(cornersOf(*cloth->deformedMesh()->mesh())[2], {0.1f, 1.0f, -1.0f},
           PhVector3f::UnitX());
  cloth->setRadius(0.3f);
  expectAt(cornersOf(*cloth->deformedMesh()->mesh())[2], {0.3f, 1.0f, -1.0f},
           PhVector3f::UnitX());
}

// A point on a seam has a corner for each side of it, and else one for all.
TEST(PhDeformableComponent3d, APointHasACornerForEachTextureCoordinate) {
  PhDeformableComponent3d cloth;
  cloth.setDimension(2);
  cloth.setVertices({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
  cloth.setElements({0, 1, 2, 1, 3, 2});
  cloth.setTextureCoordinates(
      {{0.0f, 0.0f}, {0.5f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}, {0.6f, 0.0f}});
  cloth.setElementTextureCoordinates({0, 1, 2, 4, 3, 2});
  const auto mesh = cloth.deformedMesh()->mesh();
  EXPECT_EQ(mesh->vertexCount(), 2u * 5);
  const auto corners = cornersOf(*mesh);
  EXPECT_FLOAT_EQ(corners[1].texCoord.x(), 0.5f);
  EXPECT_FLOAT_EQ(corners[6].texCoord.x(), 0.6f);
  EXPECT_LT((corners[1].position - corners[6].position).norm(), 1e-6f);
}

// Only the outside of a body is drawn, and a rope as tubes; its triangles stay
// as they are where two of its points meet.
TEST(PhDeformableComponent3d, BodiesAndRopesAreDrawn) {
  PhDeformableComponent3d body;
  body.setDimension(3);
  body.setVertices({{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}, {1, 1, 1}});
  body.setElements({0, 1, 2, 3, 1, 2, 3, 4});
  EXPECT_EQ(body.deformedMesh()->mesh()->indexCount(), 6u * 6);

  PhNode3d node("Rope");
  auto rope = std::make_shared<PhDeformableComponent3d>();
  node.addComponent(rope);
  rope->setDimension(1);
  rope->setRadius(0.5f);
  rope->setVertices({{0, 0, 0}, {1, 0, 0}, {2, 0, 0}});
  rope->setElements({0, 1, 1, 2});
  const auto mesh = rope->deformedMesh()->mesh();
  EXPECT_EQ(mesh->indexCount(), 2u * 8 * 6);
  EXPECT_LT((mesh->localBounds().min - PhVector3f(0, -0.5f, -0.5f)).norm(),
            1e-5f);
  EXPECT_LT((mesh->localBounds().max - PhVector3f(2, 0.5f, 0.5f)).norm(),
            1e-5f);
  rope->applyWorldVertices({{0, 0, 0}, {0, 0, 0}, {2, 0, 0}});
  const auto met = rope->deformedMesh()->mesh();
  EXPECT_EQ(met->indexCount(), mesh->indexCount());
  for (const PhMesh3d::Vertex &vertex : met->vertices())
    EXPECT_NEAR(vertex.normal.norm(), 1.0f, 1e-5f);
}
