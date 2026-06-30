#include <PhColliderComponent3d.hpp>
#include <PhCollisionShapeResource.hpp>
#include <PhJointComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhPhysicsMaterialResource.hpp>
#include <PhPhysicsServer.hpp>
#include <PhRigidBodyComponent3d.hpp>
#include <PhScene3d.hpp>
#include <gtest/gtest.h>
#include <memory>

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
    caps.rigidBodies = true;
    caps.joints = true;
    caps.raycasts = true;
    return caps;
  }

  std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &) override {
    return std::make_unique<TestPhysicsWorld>();
  }

  std::string providerName;
};

} // namespace

TEST(PhPhysicsServerTest, RegistersProvidersAndDefaultFallback) {
  PhPhysicsServer server;
  ASSERT_TRUE(server.initialize());

  server.registerProvider(std::make_shared<TestPhysicsProvider>("test-a"));
  server.registerProvider(std::make_shared<TestPhysicsProvider>("test-b"));

  EXPECT_TRUE(server.hasProvider("test-a"));
  EXPECT_TRUE(server.hasProvider("test-b"));
  ASSERT_NE(server.getDefaultProvider(), nullptr);
  EXPECT_EQ(server.getDefaultProvider()->name(), "test-a");

  server.setDefaultProvider("test-b");
  ASSERT_NE(server.getDefaultProvider(), nullptr);
  EXPECT_EQ(server.getDefaultProvider()->name(), "test-b");

  server.unregisterProvider("test-b");
  ASSERT_NE(server.getDefaultProvider(), nullptr);
  EXPECT_EQ(server.getDefaultProvider()->name(), "test-a");

  server.finalize();
}

TEST(PhPhysicsScene3dTest, BuildsSnapshotFromPhysicsComponents) {
  PhScene3d scene;
  scene.setPhysicsEnabled(true);
  scene.setPhysicsBackendName("test");
  scene.setPhysicsGravity({0.0f, -3.0f, 0.0f});
  scene.setPhysicsSubsteps(4);

  auto shape = std::make_shared<PhCollisionShapeResource>();
  shape->setShapeType(PhCollisionShapeType::Box);
  shape->setHalfExtents({1.0f, 2.0f, 3.0f});

  auto material = std::make_shared<PhPhysicsMaterialResource>();
  material->setFriction(0.25f);
  material->setRestitution(0.5f);
  material->setDensity(2.0f);

  auto *node = new PhNode3d("Body");
  node->transform().setPosition({1.0f, 2.0f, 3.0f});

  auto body = std::make_shared<PhRigidBodyComponent3d>();
  body->setMotionType(PhPhysicsBodyMotion::Dynamic);
  body->setMass(5.0f);
  body->setLinearVelocity({1.0f, 0.0f, 0.0f});

  auto collider = std::make_shared<PhColliderComponent3d>();
  collider->setShape(shape);
  collider->setMaterial(material);
  collider->setTrigger(true);
  collider->setLayer(2);
  collider->setMask(7);

  node->addComponent(body);
  node->addComponent(collider);
  scene.getRootNode()->addChild(node);

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();

  EXPECT_EQ(snapshot.world.sceneId, scene.getId());
  EXPECT_EQ(snapshot.world.gravity, PhVector3f(0.0f, -3.0f, 0.0f));
  EXPECT_EQ(snapshot.world.substeps, 4);
  ASSERT_EQ(snapshot.bodies.size(), 1u);
  ASSERT_EQ(snapshot.colliders.size(), 1u);
  ASSERT_EQ(snapshot.shapes.size(), 1u);
  ASSERT_EQ(snapshot.materials.size(), 1u);

  EXPECT_EQ(snapshot.bodies[0].bodyId, body->getId());
  EXPECT_EQ(snapshot.bodies[0].nodeId, node->getId());
  EXPECT_EQ(snapshot.bodies[0].motion, PhPhysicsBodyMotion::Dynamic);
  EXPECT_FLOAT_EQ(snapshot.bodies[0].mass, 5.0f);
  EXPECT_EQ(snapshot.colliders[0].shapeId, shape->getId());
  EXPECT_EQ(snapshot.colliders[0].materialId, material->getId());
  EXPECT_TRUE(snapshot.colliders[0].trigger);
  EXPECT_EQ(snapshot.colliders[0].layer, 2u);
  EXPECT_EQ(snapshot.colliders[0].mask, 7u);
  EXPECT_EQ(snapshot.shapes[0].halfExtents, PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_FLOAT_EQ(snapshot.materials[0].friction, 0.25f);
}

TEST(PhPhysicsScene3dTest, AppliesPhysicsWriteBackByNodeId) {
  PhScene3d scene;
  auto *node = new PhNode3d("Body");
  auto body = std::make_shared<PhRigidBodyComponent3d>();
  node->addComponent(body);
  scene.getRootNode()->addChild(node);

  PhPhysicsBodyWriteBack bodyWriteBack;
  bodyWriteBack.bodyId = body->getId();
  bodyWriteBack.nodeId = node->getId();
  bodyWriteBack.localTransform.setPosition({3.0f, 4.0f, 5.0f});
  bodyWriteBack.linearVelocity = {0.0f, 2.0f, 0.0f};
  bodyWriteBack.angularVelocity = {0.0f, 0.0f, 3.0f};
  bodyWriteBack.hasTransform = true;
  bodyWriteBack.hasVelocity = true;

  PhPhysicsWriteBack writeBack;
  writeBack.bodies.push_back(bodyWriteBack);
  scene.applyPhysicsWriteBack(writeBack);

  EXPECT_EQ(node->transform().position(), PhVector3f(3.0f, 4.0f, 5.0f));
  EXPECT_EQ(body->getLinearVelocity(), PhVector3f(0.0f, 2.0f, 0.0f));
  EXPECT_EQ(body->getAngularVelocity(), PhVector3f(0.0f, 0.0f, 3.0f));
}
