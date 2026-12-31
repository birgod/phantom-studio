#include <PhEngine.hpp>
#include <core/PhObjectChanges.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhRef.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhPhysicsReader3d.hpp>
#include <scene/3d/PhPhysicsWriter3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhParticleForceComponent3d.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhCopyBodiesComponent3d.hpp>
#include <scene/3d/components/physics/PhDeformableComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>

#include <functional>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What physics is told of a scene is kept from step to step: whatever was done
// to the scene, it is what telling all of it anew says. What comes back goes to
// the nodes it is of, whichever those are by then.
namespace {

using Motion = PhPhysicsBodyMotion;

class PhPhysicsReaderTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  size_t random(size_t below) { return numbers() % below; }
  float somewhere() { return static_cast<float>(random(400)) * 0.1f - 20.0f; }
  PhVector3f anywhere() { return {somewhere(), somewhere(), somewhere()}; }

  void SetUp() override {
    for (int i = 0; i < 4; ++i) {
      auto shape = std::make_shared<PhCollisionShapeResource>();
      shape->setRadius(0.5f + static_cast<float>(i));
      if (i == 3) {
        shape->setShapeType(PhCollisionShapeType::ConvexHull);
        shape->setMesh(PhRef<PhMesh3dResource>(mesh));
      }
      shapes.push_back(std::move(shape));
      materials.push_back(std::make_shared<PhPhysicsMaterialResource>());
    }
    setBox(1.0f);
    world = std::make_shared<PhPhysicsWorldComponent3d>();
    scene.createNode("World")->addComponent(world);
    for (int i = 0; i < 40; ++i)
      put();
    addSoft(*any());
    addSoft(*any());
    scene.load();
  }

  void setBox(float size) {
    mesh->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(size, size, size));
  }

  std::vector<PhNode3d *> all() {
    std::vector<PhNode3d *> nodes;
    for (PhObject *object : scene.collectObjects())
      if (auto *node = dynamic_cast<PhNode3d *>(object);
          node && node != world->node())
        nodes.push_back(node);
    return nodes;
  }
  PhNode3d *any() {
    const auto nodes = all();
    return nodes.empty() ? scene.rootNode() : nodes[random(nodes.size())];
  }
  template <typename T> T *any() {
    std::vector<T *> found;
    for (PhNode3d *node : all())
      for (T *one : node->getComponents<T>())
        found.push_back(one);
    return found.empty() ? nullptr : found[random(found.size())];
  }

  void addBody(PhNode3d &node) {
    auto body = std::make_shared<PhRigidBodyComponent3d>();
    body->setMotionType(static_cast<Motion>(random(3)));
    if (!random(4))
      body->setForceMask(1);
    node.addComponent(body);
  }
  void addCollider(PhNode3d &node) {
    auto collider = std::make_shared<PhColliderComponent3d>();
    if (random(8))
      collider->setShape(shapes[random(shapes.size())]);
    if (random(2))
      collider->setMaterial(materials[random(materials.size())]);
    node.addComponent(collider);
  }
  void addSoft(PhNode3d &node) {
    auto soft = std::make_shared<PhDeformableComponent3d>();
    if (random(4)) // else there is nothing of it yet
      soft->setVertices({anywhere(), anywhere(), anywhere(), anywhere()});
    soft->setElements({0, 1, 2, 1, 3, 2});
    soft->setForceMask(static_cast<uint32_t>(random(2)));
    node.addComponent(soft);
  }
  PhNode3d *put() {
    PhNode3d *above = random(3) ? any() : scene.rootNode();
    PhNode3d *node = above->createChild("Node");
    node->transform().setPosition(anywhere());
    if (random(2))
      addBody(*node);
    for (size_t i = random(3); i > 0; --i)
      addCollider(*node);
    return node;
  }

  // One thing that people, scripts or other parts of the program do.
  void change() {
    PhNode3d *node = any();
    auto *body = any<PhRigidBodyComponent3d>();
    auto *collider = any<PhColliderComponent3d>();
    auto *soft = any<PhDeformableComponent3d>();
    switch (random(33)) {
    case 0:
      put();
      break;
    case 1:
      if (node != scene.rootNode() && node->childCount() < 3)
        node->parent()->takeChild(node);
      break;
    case 2:
      if (PhNode3d *under = any();
          node != scene.rootNode() && under != node && !isUnder(*under, *node))
        node->moveTo(*under);
      break;
    case 3:
      node->setActive(!node->isActive());
      break;
    case 4:
      node->setFlag(PhNodeFlag::EditorOnly,
                    !node->hasFlag(PhNodeFlag::EditorOnly));
      break;
    case 5:
      if (body)
        body->setEnabled(!body->isEnabled());
      break;
    case 6:
      if (collider)
        collider->setEnabled(!collider->isEnabled());
      break;
    case 7:
      if (body)
        body->node()->removeComponent(body);
      break;
    case 8:
      addBody(*node);
      break;
    case 9:
      addCollider(*node);
      break;
    case 10:
      node->transform().setPosition(anywhere());
      break;
    case 11:
      if (body)
        body->setMotionType(static_cast<Motion>(random(3)));
      break;
    case 12:
      if (body)
        body->setPosedFromOutside(!body->isPosedFromOutside());
      break;
    case 13:
      if (body) {
        body->setMass(static_cast<float>(1 + random(9)));
        body->setLinearVelocity(anywhere());
      }
      break;
    case 14:
      if (collider)
        collider->setShape(random(4) ? shapes[random(shapes.size())] : nullptr);
      break;
    case 15:
      if (collider)
        collider->setMaterial(materials[random(materials.size())]);
      break;
    case 16:
      if (collider)
        collider->setLocalTransform(PhTransformf(anywhere()));
      break;
    case 17:
      shapes[random(shapes.size())]->setRadius(
          static_cast<float>(1 + random(9)));
      break;
    case 18:
      materials[random(materials.size())]->setFriction(
          static_cast<float>(random(10)) * 0.1f);
      break;
    case 19:
      setBox(static_cast<float>(1 + random(9)));
      break;
    case 20:
      world->setGravity(anywhere());
      break;
    case 21:
      if (auto *other = any<PhRigidBodyComponent3d>(); other && body) {
        auto joint = std::make_shared<PhJointComponent3d>();
        joint->setConnectedBody(PhRef<PhRigidBodyComponent3d>(other));
        body->node()->addComponent(joint);
        auto actuator = std::make_shared<PhActuatorComponent3d>();
        actuator->setTargetJoint(PhRef<PhJointComponent3d>(joint.get()));
        node->addComponent(actuator);
      }
      break;
    case 22:
      if (auto *actuator = any<PhActuatorComponent3d>())
        actuator->setControl(somewhere());
      break;
    case 23:
      // A world of its own for what is under it, or none again.
      if (auto *own = node->getComponent<PhPhysicsWorldComponent3d>())
        node->removeComponent(own);
      else if (!random(4))
        node->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());
      break;
    case 24: // as physics does it, by the hundred
      for (PhNode3d *one : all())
        if (auto *falls = one->getComponent<PhRigidBodyComponent3d>()) {
          one->transform().setPositionAndRotation(
              anywhere(), PhQuaternionf(PhVector3f::UnitY(), somewhere()));
          falls->setLinearVelocity(anywhere());
          falls->setAngularVelocity(anywhere());
        }
      break;
    case 25:
      if (body)
        body->setForceMask(static_cast<uint32_t>(random(2)));
      break;
    case 26:
      if (body) {
        body->setFluidModel(random(2) ? PhPhysicsFluidModel::Drag
                                      : PhPhysicsFluidModel::Disabled);
        body->setFluidDensity(static_cast<float>(random(3)));
      }
      break;
    case 28:
      if (!random(3))
        addSoft(*node);
      break;
    case 29:
      if (soft && random(3))
        soft->setMass(static_cast<float>(1 + random(9)));
      else if (soft)
        soft->setElements(random(2) ? std::vector<uint32_t>{0, 1, 2}
                                    : std::vector<uint32_t>{0, 1});
      break;
    case 30:
      if (soft)
        soft->setVertices({anywhere(), anywhere(), anywhere(), anywhere()});
      break;
    case 31:
      if (soft && random(4))
        soft->setForceMask(static_cast<uint32_t>(random(2)));
      else if (soft)
        soft->node()->removeComponent(soft);
      break;
    case 32: // as physics does it
      if (soft)
        soft->applyWorldVertices(
            {anywhere(), anywhere(), anywhere(), anywhere()});
      break;
    case 27: // more than anyone keeps
      for (size_t i = 0; i <= PhObjectChanges::kKept; ++i)
        PhObjectChanges::add(0);
      break;
    }
  }

  static bool isUnder(const PhNode3d &node, const PhNode3d &above) {
    for (const PhNode3d *n = &node; n; n = n->parent())
      if (n == &above)
        return true;
    return false;
  }

  static void expectSame(const PhPhysicsSceneSnapshot &kept,
                         const PhPhysicsSceneSnapshot &anew) {
    EXPECT_TRUE(kept.world == anew.world);
    EXPECT_TRUE(kept.bodies == anew.bodies)
        << kept.bodies.size() << " / " << anew.bodies.size();
    EXPECT_TRUE(kept.colliders == anew.colliders)
        << kept.colliders.size() << " / " << anew.colliders.size();
    EXPECT_TRUE(kept.shapes == anew.shapes)
        << kept.shapes.size() << " / " << anew.shapes.size();
    EXPECT_TRUE(kept.materials == anew.materials);
    EXPECT_TRUE(kept.joints == anew.joints);
    EXPECT_TRUE(kept.actuators == anew.actuators);
    EXPECT_TRUE(kept.tendons == anew.tendons);
    EXPECT_TRUE(kept.jointCouplings == anew.jointCouplings);
    EXPECT_TRUE(kept.deformables == anew.deformables)
        << kept.deformables.size() << " / " << anew.deformables.size();
  }

  // Of `snapshot`, what one of the same structure may not have another of.
  static PhPhysicsSceneSnapshot fixedOf(PhPhysicsSceneSnapshot snapshot) {
    for (PhPhysicsBodyDesc &body : snapshot.bodies) {
      body.localTransform = {};
      if (body.motion != Motion::Static)
        body.worldTransform = {};
      body.linearVelocity = body.angularVelocity = PhVector3f::Zero();
      body.pull = {};
    }
    for (PhPhysicsActuatorDesc &actuator : snapshot.actuators)
      actuator.control = 0.0f;
    for (PhPhysicsDeformableDesc &soft : snapshot.deformables)
      soft.pulls.clear();
    return snapshot;
  }

  // Before the scene: what refers to it is to outlive it.
  std::mt19937 numbers{11};
  std::shared_ptr<PhMesh3dResource> mesh = std::make_shared<PhMesh3dResource>();
  std::vector<std::shared_ptr<PhCollisionShapeResource>> shapes;
  std::vector<std::shared_ptr<PhPhysicsMaterialResource>> materials;
  std::shared_ptr<PhPhysicsWorldComponent3d> world;
  PhScene3d scene;
};

} // namespace

TEST_F(PhPhysicsReaderTest, WhatIsKeptIsWhatTheSceneSaysAnew) {
  PhPhysicsReader3d reader;
  PhPhysicsSceneSnapshot before;
  size_t same = 0;
  for (int step = 0; step < 1500; ++step) {
    for (size_t i = random(3); i > 0; --i)
      change();
    const PhPhysicsSceneSnapshot &kept = *reader.read(scene, *world);
    expectSame(kept, scene.buildPhysicsSnapshot(world.get()));
    ASSERT_NE(kept.structure, 0u);
    if (kept.structure == before.structure) {
      ++same;
      expectSame(fixedOf(kept), fixedOf(before));
    }
    if (HasFailure())
      FAIL() << "after step " << step;
    before = kept;
  }
  EXPECT_GT(same, 300u);
}

TEST_F(PhPhysicsReaderTest, OnlyWhatMovesIsNoOtherStructure) {
  PhPhysicsReader3d reader;
  PhNode3d *node = scene.createNode("Falls");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  node->addComponent(body);
  addCollider(*node);
  const uint64_t first = reader.read(scene, *world)->structure;
  ASSERT_NE(first, 0u);

  node->transform().setPosition({1.0f, 2.0f, 3.0f});
  body->setLinearVelocity({0.0f, -1.0f, 0.0f});
  scene.createNode("Something else");
  EXPECT_EQ(reader.read(scene, *world)->structure, first);

  body->setMass(3.0f);
  const uint64_t second = reader.read(scene, *world)->structure;
  EXPECT_NE(second, first);
  body->setMotionType(Motion::Static);
  const uint64_t third = reader.read(scene, *world)->structure;
  EXPECT_NE(third, second);
  // Where what never moves is, is built into a world.
  node->transform().setPosition({0.0f, 2.0f, 3.0f});
  EXPECT_NE(reader.read(scene, *world)->structure, third);

  // No two readers have one in common, and one that is anyone's has none.
  EXPECT_NE(PhPhysicsReader3d().read(scene, *world)->structure,
            reader.read(scene, *world)->structure);
  EXPECT_EQ(scene.buildPhysicsSnapshot(world.get()).structure, 0u);
}

// It bends all the time, and is told of as it was authored: nothing else is to
// be looked at again for it.
TEST_F(PhPhysicsReaderTest, ASoftBodyThatBendsIsNoOtherStructure) {
  auto force = std::make_shared<PhParticleForceComponent3d>();
  force->setGroup(1);
  scene.createNode("Force")->addComponent(force);
  PhNode3d *node = scene.createNode("Cloth");
  auto soft = std::make_shared<PhDeformableComponent3d>();
  soft->setVertices({anywhere(), anywhere(), anywhere()});
  soft->setElements({0, 1, 2});
  soft->setForceMask(1);
  node->addComponent(soft);
  PhPhysicsReader3d reader;
  uint64_t before = reader.read(scene, *world)->structure;
  ASSERT_NE(before, 0u);
  const auto isOther = [&] {
    const auto &kept = *reader.read(scene, *world);
    expectSame(kept, scene.buildPhysicsSnapshot(world.get()));
    return std::exchange(before, kept.structure) != kept.structure;
  };
  for (int again = 0; again < 3; ++again) {
    soft->applyWorldVertices({anywhere(), anywhere(), anywhere()});
    EXPECT_FALSE(isOther());
  }
  soft->setYoung(5.0f);
  EXPECT_TRUE(isOther());
  soft->setPins({{.vertex = 1, .bodyId = "body"}});
  EXPECT_TRUE(isOther());
  // Where it is, is built into a world.
  node->transform().setPosition(anywhere());
  EXPECT_TRUE(isOther());
  EXPECT_FALSE(isOther());
}

TEST_F(PhPhysicsReaderTest, WhatIsInSettingsIsAnotherStructure) {
  PhPhysicsReader3d reader;
  PhNode3d *node = scene.createNode("Falls");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  node->addComponent(body);
  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setMaterial(materials[0]);
  node->addComponent(collider);
  uint64_t before = reader.read(scene, *world)->structure;
  const auto isOther = [&] {
    const auto &kept = *reader.read(scene, *world);
    expectSame(kept, scene.buildPhysicsSnapshot(world.get()));
    return std::exchange(before, kept.structure) != kept.structure;
  };
  for (int again = 0; again < 2; ++again) {
    std::vector<std::shared_ptr<PhPhysicsSettingsResource>> settings;
    for (int i = 0; i < 4; ++i)
      settings.push_back(std::make_shared<PhPhysicsSettingsResource>());
    body->setSettings(settings[0]);
    EXPECT_TRUE(isOther());
    collider->setSettings(settings[1]);
    EXPECT_TRUE(isOther());
    materials[0]->setSettings(settings[2]);
    EXPECT_TRUE(isOther());
    world->setSettings(settings[3]);
    EXPECT_TRUE(isOther());
    for (const auto &one : settings) {
      EXPECT_FALSE(isOther());
      one->setName(one->name() + "another");
      EXPECT_TRUE(isOther());
    }
    node->transform().setPosition(anywhere());
    EXPECT_FALSE(isOther());
  }
}

TEST_F(PhPhysicsReaderTest, AnotherIdIsTold) {
  PhPhysicsReader3d reader;
  reader.read(scene, *world);
  any<PhRigidBodyComponent3d>()->setId("body");
  any<PhColliderComponent3d>()->setId("collider");
  shapes[0]->setId("shape");
  materials[0]->setId("material");
  expectSame(*reader.read(scene, *world),
             scene.buildPhysicsSnapshot(world.get()));
}

TEST_F(PhPhysicsReaderTest, CopiesAreToldAnewBesideWhatIsKept) {
  PhNode3d *node = scene.createNode("Copies");
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  copies->setMesh(PhRef<PhMesh3dResource>(mesh));
  copies->change(&PhMeshCopySettings::layout, PhMeshCopyLayout::Line, "layout");
  copies->change(&PhMeshCopySettings::count, 3, "count");
  node->addComponent(copies);
  node->addComponent(std::make_shared<PhCopyBodiesComponent3d>());
  addBody(*node);
  scene.start();
  scene.step(1.0 / 60.0);

  PhPhysicsReader3d reader;
  const size_t others = scene.buildPhysicsSnapshot(world.get()).bodies.size();
  ASSERT_GE(others, 3u);
  for (int count : {3, 5, 2}) {
    copies->change(&PhMeshCopySettings::count, count, "count");
    scene.step(1.0 / 60.0);
    for (int again = 0; again < 2; ++again) {
      const PhPhysicsSceneSnapshot &kept = *reader.read(scene, *world);
      EXPECT_EQ(kept.structure, 0u);
      EXPECT_EQ(kept.bodies.size(), others - 3 + static_cast<size_t>(count));
      expectSame(kept, scene.buildPhysicsSnapshot(world.get()));
    }
  }
}

TEST_F(PhPhysicsReaderTest, ForcesPullWhereABodyIsByNow) {
  PhNode3d *node = scene.createNode("Pulled");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setForceMask(2);
  node->addComponent(body);
  auto force = std::make_shared<PhParticleForceComponent3d>();
  force->setGroup(2);
  scene.createNode("Force")->addComponent(force);
  PhPhysicsReader3d reader;
  for (float x : {1.0f, -1.0f, 2.0f}) {
    node->transform().setPosition({x, 1.0f, 0.0f});
    expectSame(*reader.read(scene, *world),
               scene.buildPhysicsSnapshot(world.get()));
  }
  body->setForceMask(0);
  expectSame(*reader.read(scene, *world),
             scene.buildPhysicsSnapshot(world.get()));
  EXPECT_FALSE(reader.read(scene, *world)->bodies.back().pull.isAny());
}

// ── What comes back ─────────────────────────────────────────────────────────

namespace {

PhPhysicsWriteBack backOf(const std::vector<PhNode3d *> &nodes, float height) {
  PhPhysicsWriteBack result;
  for (PhNode3d *node : nodes) {
    PhPhysicsBodyWriteBack &body = result.bodies.emplace_back();
    body.nodeId = node->id();
    body.bodyId = node->getComponent<PhRigidBodyComponent3d>()->id();
    body.worldTransform.setPosition(
        {static_cast<float>(result.bodies.size()), height, 0.0f});
    body.linearVelocity = {0.0f, height, 0.0f};
    body.hasTransform = body.transformIsWorld = body.hasVelocity = true;
  }
  return result;
}

float heightOf(const PhNode3d &node) { return node.worldMatrix()(1, 3); }

} // namespace

TEST_F(PhPhysicsReaderTest, WhatComesBackGoesToTheNodesThereAreByNow) {
  const auto make = [&](PhNode3d &above) {
    PhNode3d *node = above.createChild("Body");
    node->addComponent(std::make_shared<PhRigidBodyComponent3d>());
    return node;
  };
  PhNode3d *under = scene.createNode("Under");
  under->transform().setPosition({0.0f, 7.0f, 0.0f});
  PhNode3d *one = make(*scene.rootNode());
  PhNode3d *two = make(*under);
  PhNode3d *three = make(*two); // whose own parent is a body
  PhPhysicsWriter3d writer;
  // The one below comes first.
  writer.apply(scene, backOf({three, two, one}, 2.0f));
  EXPECT_NEAR(heightOf(*one), 2.0f, 1e-5f);
  EXPECT_NEAR(heightOf(*two), 2.0f, 1e-5f);
  EXPECT_NEAR(heightOf(*three), 2.0f, 1e-5f);
  EXPECT_NEAR(three->worldMatrix()(0, 3), 1.0f, 1e-5f);

  // Others, in another order.
  PhNode3d *four = make(*scene.rootNode());
  writer.apply(scene, backOf({one, four, two, three}, 3.0f));
  for (const PhNode3d *node : {one, two, three, four})
    EXPECT_NEAR(heightOf(*node), 3.0f, 1e-5f);

  // Moved elsewhere, and one that is gone.
  two->moveTo(*one);
  const auto result = backOf({one, four, two, three}, 4.0f);
  scene.rootNode()->takeChild(four);
  writer.apply(scene, result);
  for (const PhNode3d *node : {one, two, three})
    EXPECT_NEAR(heightOf(*node), 4.0f, 1e-5f);

  // Another in its place, under the same ids.
  PhNode3d *again = make(*scene.rootNode());
  again->setId(result.bodies[1].nodeId);
  again->getComponent<PhRigidBodyComponent3d>()->setId(result.bodies[1].bodyId);
  writer.apply(scene, result);
  EXPECT_NEAR(heightOf(*again), 4.0f, 1e-5f);
}

TEST_F(PhPhysicsReaderTest, ABodyThatLiesStillTellsNobody) {
  PhNode3d *under = scene.createNode("Under");
  under->transform().setPosition({1.0f, 7.0f, 2.0f});
  under->transform().setRotation(PhQuaternionf(PhVector3f::UnitY(), 0.7f));
  PhNode3d *node = under->createChild("Body");
  node->addComponent(std::make_shared<PhRigidBodyComponent3d>());
  PhPhysicsWriter3d writer;
  auto result = backOf({node}, 2.0f);
  result.bodies[0].worldTransform.setRotation(
      PhQuaternionf(PhVector3f::UnitX(), 0.3f));
  writer.apply(scene, result);
  writer.take(result, 0.1, 100, 1000.0);
  const uint64_t still = node->propertyRevision();
  for (uint64_t i = 1; i < 5; ++i) {
    writer.apply(scene, result);
    writer.take(result, 0.1 + 0.1 * static_cast<double>(i), 100 + 100 * i,
                1000.0);
    writer.present(scene, 150 + 100 * i, 1000.0);
  }
  EXPECT_EQ(node->propertyRevision(), still);
}

// Whoever changes one that lies still, or what it is under, it goes back to
// where physics has it.
TEST_F(PhPhysicsReaderTest, WhatLiesStillIsPutBackWhenItIsMoved) {
  PhNode3d *above = scene.createNode("Above");
  PhNode3d *under = above->createChild("Under");
  PhNode3d *node = under->createChild("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  node->addComponent(body);
  PhNode3d *below = node->createChild("Between")->createChild("Below");
  below->addComponent(std::make_shared<PhRigidBodyComponent3d>());
  PhPhysicsWriter3d writer;
  uint64_t step = 0;
  float height = 2.0f;
  const auto apply = [&] {
    const auto result = backOf({below, node}, height);
    ++step;
    writer.apply(scene, result);
    writer.take(result, 0.1 * static_cast<double>(step), 100 * step, 1000.0);
  };
  const auto present = [&] { writer.present(scene, 100 * step + 99, 1000.0); };
  const auto expectThere = [&] {
    EXPECT_NEAR(heightOf(*node), height, 1e-4f);
    EXPECT_NEAR(node->worldMatrix()(0, 3), 2.0f, 1e-4f);
    EXPECT_NEAR(heightOf(*below), height, 1e-4f);
    EXPECT_NEAR(below->worldMatrix()(0, 3), 1.0f, 1e-4f);
    EXPECT_EQ(body->linearVelocity().y(), height);
  };
  const auto settle = [&] {
    for (int i = 0; i < 4; ++i) {
      apply();
      present();
    }
    expectThere();
  };
  const std::vector<std::function<void()>> changes{
      [&] { node->transform().setPosition({5.0f, 5.0f, 5.0f}); },
      [&] { below->transform().setPosition({5.0f, 5.0f, 5.0f}); },
      [&] { below->parent()->transform().setPosition({0.0f, 1.0f, 0.0f}); },
      [&] { under->transform().setPosition({3.0f, 0.0f, 0.0f}); },
      [&] { above->transform().setRotation({PhVector3f::UnitZ(), 0.5f}); },
      [&] { body->setLinearVelocity({9.0f, 9.0f, 9.0f}); },
      [&] { node->moveTo(*scene.rootNode()); },
      [&] { height = 3.0f; },
  };
  for (const auto &change : changes) {
    settle();
    change(); // between two steps
    apply();
    expectThere();
    settle();
    apply();
    change(); // within one, as a script does
    if (height == 2.0f) {
      present();
      EXPECT_NEAR(heightOf(*node), height, 1e-4f);
      EXPECT_NEAR(heightOf(*below), height, 1e-4f);
    }
    apply();
    expectThere();
  }
  // Taken in hand and let go again, it goes on from where physics has it.
  settle();
  body->setMotionType(Motion::Kinematic);
  node->transform().setPosition({5.0f, 5.0f, 5.0f});
  for (int i = 0; i < 3; ++i) {
    apply();
    present();
    EXPECT_NEAR(heightOf(*node), 5.0f, 1e-4f);
    EXPECT_NEAR(heightOf(*below), height, 1e-4f);
  }
  body->setMotionType(Motion::Dynamic);
  settle();
}

TEST_F(PhPhysicsReaderTest, BodiesAreShownOnTheirWay) {
  PhNode3d *node = scene.createNode("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  node->addComponent(body);
  PhPhysicsWriter3d writer;
  const auto show = [&](float height, double time, uint64_t now) {
    const auto result = backOf({node}, height);
    writer.apply(scene, result);
    writer.take(result, time, now, 1000.0);
  };
  show(0.0f, 0.1, 100);
  show(1.0f, 0.2, 200);
  EXPECT_NEAR(heightOf(*node), 1.0f, 1e-5f); // for whoever reads it
  writer.present(scene, 250, 1000.0);
  EXPECT_NEAR(heightOf(*node), 0.5f, 1e-4f);
  writer.present(scene, 300, 1000.0);
  EXPECT_NEAR(heightOf(*node), 1.0f, 1e-4f);

  // It keeps on its way though another body came to be before it.
  PhNode3d *other = scene.createNode("Other");
  other->addComponent(std::make_shared<PhRigidBodyComponent3d>());
  const auto both = backOf({other, node}, 2.0f);
  writer.apply(scene, both);
  writer.take(both, 0.3, 300, 1000.0);
  writer.present(scene, 350, 1000.0);
  EXPECT_NEAR(heightOf(*node), 1.5f, 1e-4f);
  EXPECT_NEAR(heightOf(*other), 2.0f, 1e-4f);

  // Taken in hand, it is where its node is.
  body->setMotionType(Motion::Kinematic);
  writer.apply(scene, both);
  writer.take(both, 0.4, 400, 1000.0);
  node->transform().setPosition({0.0f, 9.0f, 0.0f});
  writer.present(scene, 450, 1000.0);
  EXPECT_NEAR(heightOf(*node), 9.0f, 1e-5f);

  // Paused, nothing is under way.
  body->setMotionType(Motion::Dynamic);
  writer.rest();
  writer.present(scene, 500, 1000.0);
  EXPECT_NEAR(heightOf(*node), 9.0f, 1e-5f);
}
