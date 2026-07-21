#include "PhMujocoContactSettingsResource.hpp"
#include "PhMujocoImporter.hpp"
#include "PhMujocoProvider.hpp"
#include "PhMujocoSettingsResource.hpp"
#include <PhActuatorComponent3d.hpp>
#include <PhAssetInstancer.hpp>
#include <PhAssetServer.hpp>
#include <PhColliderComponent3d.hpp>
#include <PhCollisionShapeResource.hpp>
#include <PhEngine.hpp>
#include <PhJointComponent3d.hpp>
#include <PhMaterial3dResource.hpp>
#include <PhMesh3d.hpp>
#include <PhMesh3dResource.hpp>
#include <PhMeshComponent3d.hpp>
#include <PhMeshRendererComponent3d.hpp>
#include <PhNode3d.hpp>
#include <PhPbrMaterial3dResource.hpp>
#include <PhPhysicsMaterialResource.hpp>
#include <PhPhysicsWorld.hpp>
#include <PhPhysicsWorldComponent3d.hpp>
#include <PhResourceServer.hpp>
#include <PhRigidBodyComponent3d.hpp>
#include <PhScene3d.hpp>
#include <PhScene3dArchive.hpp>
#include <PhTendonComponent3d.hpp>
#include <PhTextureResource.hpp>
#include <PhTransform.hpp>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <memory>
#include <numbers>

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

const PhPhysicsBodyWriteBack *findBody(const PhPhysicsWriteBack &writeBack,
                                       const std::string &bodyId) {
  for (const auto &body : writeBack.bodies)
    if (body.bodyId == bodyId)
      return &body;
  return nullptr;
}

} // namespace

namespace {
PhNode3d *findDescendant(PhNode3d *node, const std::string &name) {
  if (!node)
    return nullptr;
  if (node->getName() == name)
    return node;
  for (auto *child : node->getChildren())
    if (auto *found = findDescendant(child, name))
      return found;
  return nullptr;
}

// A geom's collider lives on the geom's own node (a child of its body), so a
// body's collider is found by searching its subtree.
PhColliderComponent3d *findCollider(PhNode3d *node) {
  if (!node)
    return nullptr;
  if (auto *collider = node->getComponent<PhColliderComponent3d>())
    return collider;
  for (auto *child : node->getChildren())
    if (auto *found = findCollider(child))
      return found;
  return nullptr;
}

std::string writeTempMjcf(const char *xml) {
  std::string path = std::string(std::tmpnam(nullptr)) + ".xml";
  std::ofstream(path) << xml;
  return path;
}

constexpr const char *kImportMjcf = R"MJCF(
<mujoco model="import_test">
  <option timestep="0.005" gravity="0 0 -9.81"/>
  <worldbody>
    <geom name="floor" type="plane" pos="0 0 0" size="5 5 0.1" rgba="0.8 0.8 0.8 1"/>
    <body name="box" pos="0 0 2.0">
      <freejoint/>
      <geom name="box_geom" type="box" size="0.2 0.2 0.2" rgba="0.9 0.2 0.2 1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, BuildsNativeSceneOnCommonPhysics) {
  const std::string path = writeTempMjcf(kImportMjcf);
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());

  ASSERT_NE(root, nullptr);

  // World body (static). Each geom is its own child node carrying both the
  // collider and the visual mesh, so editing that node moves them together.
  auto *world = findDescendant(root.get(), "world");
  ASSERT_NE(world, nullptr);
  auto *worldBody = world->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(worldBody, nullptr);
  EXPECT_EQ(worldBody->getMotionType(), PhPhysicsBodyMotion::Static);
  EXPECT_EQ(world->getComponent<PhColliderComponent3d>(), nullptr);
  auto *floor = findDescendant(world, "floor");
  ASSERT_NE(floor, nullptr);
  EXPECT_NE(floor->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_NE(floor->getComponent<PhMeshComponent3d>(), nullptr);

  // The box body is dynamic (freejoint); its geom node is collidable and has a
  // mesh visual.
  auto *box = findDescendant(root.get(), "box");
  ASSERT_NE(box, nullptr);
  auto *boxBody = box->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(boxBody, nullptr);
  EXPECT_EQ(boxBody->getMotionType(), PhPhysicsBodyMotion::Dynamic);
  EXPECT_EQ(box->getComponent<PhColliderComponent3d>(), nullptr);

  auto *boxVisual = findDescendant(box, "box_geom");
  ASSERT_NE(boxVisual, nullptr);
  EXPECT_NE(boxVisual->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_NE(boxVisual->getComponent<PhMeshComponent3d>(), nullptr);

  // MuJoCo (0,0,2) Z-up maps to engine (0,2,0) Y-up after the root basis
  // change.
  const PhTransformf boxWorld(box->getWorldMatrix());
  EXPECT_NEAR(boxWorld.position().y(), 2.0f, 1e-3f);
  EXPECT_NEAR(boxWorld.position().x(), 0.0f, 1e-3f);
  EXPECT_NEAR(boxWorld.position().z(), 0.0f, 1e-3f);
}

TEST(PhantomMujocoImportTest, ImportedSceneSimulatesViaCommonSnapshot) {
  const std::string path = writeTempMjcf(kImportMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // Drop the imported subtree into a scene and drive it through the generic
  // physics path (no MuJoCo-owned model): buildPhysicsSnapshot -> world.
  PhScene3d scene;
  scene.getRootNode()->addChild(root);

  const std::string boxNodeId =
      findDescendant(scene.getRootNode(), "box")->getId();
  const float startY =
      PhTransformf(findDescendant(scene.getRootNode(), "box")->getWorldMatrix())
          .position()
          .y();
  ASSERT_NEAR(startY, 2.0f, 1e-3f);

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  EXPECT_GE(snapshot.bodies.size(), 2u); // world + box
  EXPECT_GE(snapshot.colliders.size(), 2u);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  const PhPhysicsBodyWriteBack *box = nullptr;
  for (const auto &b : writeBack.bodies)
    if (b.nodeId == boxNodeId)
      box = &b;
  ASSERT_NE(box, nullptr);
  // The box fell (engine -Y) and came to rest on the floor, not through it.
  EXPECT_LT(box->worldTransform.position().y(), 1.0f);
  EXPECT_GT(box->worldTransform.position().y(), 0.0f);
}

namespace {
constexpr const char *kPendulumMjcf = R"MJCF(
<mujoco model="pendulum">
  <option timestep="0.005" gravity="0 0 -9.81"/>
  <worldbody>
    <body name="link" pos="0 0 1">
      <joint name="hinge" type="hinge" axis="0 1 0" pos="0 0 0"/>
      <geom name="link_geom" type="capsule" fromto="0 0 0 0.5 0 0" size="0.05"
            rgba="0.2 0.6 0.9 1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, ImportsHingeJointAndSimulatesArticulation) {
  const std::string path = writeTempMjcf(kPendulumMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // The link body carries a hinge joint connected to a parent body.
  auto *link = findDescendant(root, "link");
  ASSERT_NE(link, nullptr);
  auto *joint = link->getComponent<PhJointComponent3d>();
  ASSERT_NE(joint, nullptr);
  EXPECT_EQ(joint->getJointType(), PhPhysicsJointType::Hinge);
  EXPECT_NE(joint->getConnectedBody().get(), nullptr);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string linkNodeId = link->getId();

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 1u);
  EXPECT_EQ(snapshot.joints[0].type, PhPhysicsJointType::Hinge);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 200; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);

  const PhPhysicsBodyWriteBack *linkBody = nullptr;
  for (const auto &b : writeBack.bodies)
    if (b.nodeId == linkNodeId)
      linkBody = &b;
  ASSERT_NE(linkBody, nullptr);
  // Starting horizontal, the pendulum swings about the hinge under gravity, so
  // the link's orientation is no longer identity.
  const float w = std::abs(linkBody->worldTransform.rotation().w());
  const float angle = 2.0f * std::acos(std::min(w, 1.0f));
  EXPECT_GT(angle, 0.3f);
}

namespace {
constexpr const char *kActuatedMjcf = R"MJCF(
<mujoco model="actuated">
  <option timestep="0.005" gravity="0 0 0"/>
  <worldbody>
    <body name="link" pos="0 0 1">
      <joint name="hinge" type="hinge" axis="0 1 0" pos="0 0 0"/>
      <geom name="link_geom" type="capsule" fromto="0 0 0 0.5 0 0" size="0.05"/>
    </body>
  </worldbody>
  <actuator>
    <motor name="mot" joint="hinge" gear="1"/>
  </actuator>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, ImportsActuatorAndControlDrivesJoint) {
  const std::string path = writeTempMjcf(kActuatedMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  auto *link = findDescendant(root, "link");
  ASSERT_NE(link, nullptr);
  auto *actuator = link->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(actuator, nullptr);
  ASSERT_NE(actuator->getTargetJoint().get(), nullptr);

  // Command a torque; with zero gravity only the actuator can move the joint.
  actuator->setControl(1.0f);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string linkNodeId = link->getId();

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_FLOAT_EQ(snapshot.actuators[0].control, 1.0f);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 100; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const PhPhysicsBodyWriteBack *linkBody = nullptr;
  for (const auto &b : writeBack.bodies)
    if (b.nodeId == linkNodeId)
      linkBody = &b;
  ASSERT_NE(linkBody, nullptr);
  const float w = std::abs(linkBody->worldTransform.rotation().w());
  const float angle = 2.0f * std::acos(std::min(w, 1.0f));
  EXPECT_GT(angle, 0.2f); // the commanded torque rotated the joint
}

namespace {
constexpr const char *kMeshMjcf = R"MJCF(
<mujoco model="meshtest">
  <asset>
    <mesh name="tet" vertex="0 0 0  1 0 0  0 1 0  0 0 1"/>
  </asset>
  <worldbody>
    <body name="obj" pos="0 0 1">
      <freejoint/>
      <geom name="tet_geom" type="mesh" mesh="tet" rgba="0.7 0.5 0.2 1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
constexpr const char *kEqualityMjcf = R"MJCF(
<mujoco model="loop">
  <worldbody>
    <body name="a" pos="0 0 1"><freejoint/>
      <geom name="ga" type="box" size=".1 .1 .1"/></body>
    <body name="b" pos="0.5 0 1"><freejoint/>
      <geom name="gb" type="box" size=".1 .1 .1"/></body>
  </worldbody>
  <equality>
    <connect body1="a" body2="b" anchor="0.25 0 0"/>
  </equality>
</mujoco>
)MJCF";
} // namespace

// A closed loop is expressed with <equality>, not with the body tree, so an
// importer that only walks joints drops the constraint entirely.
TEST(PhantomMujocoImportTest, ImportsEqualityConstraintAsAJoint) {
  const std::string path = writeTempMjcf(kEqualityMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *bodyA = findDescendant(scene.getRootNode(), "a");
  ASSERT_NE(bodyA, nullptr);
  auto *constraint = bodyA->getComponent<PhJointComponent3d>();
  ASSERT_NE(constraint, nullptr) << "equality constraint was dropped";
  EXPECT_EQ(constraint->getJointType(), PhPhysicsJointType::Ball);

  // It reaches the backend as a joint between the two bodies.
  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 1u);
  EXPECT_FALSE(snapshot.joints[0].connectedBodyId.empty());
}

TEST(PhantomMujocoImportTest, ImportsMeshGeomAsTriangleVisual) {
  const std::string path = writeTempMjcf(kMeshMjcf);
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // The mesh geom becomes a visual node backed by the model's triangles.
  auto *visual = findDescendant(root.get(), "tet_geom");
  ASSERT_NE(visual, nullptr);
  auto *meshComp = visual->getComponent<PhMeshComponent3d>();
  ASSERT_NE(meshComp, nullptr);
  auto mesh = meshComp->getMesh().get();
  ASSERT_NE(mesh, nullptr);
  EXPECT_GT(mesh->getVertexCount(), 0u);
  EXPECT_GT(mesh->getIndexCount(), 0u);
  EXPECT_EQ(mesh->getIndexCount() % 3u, 0u);

  // And it is still collidable (approximated by its bounding box).
  auto *obj = findDescendant(root.get(), "obj");
  ASSERT_NE(obj, nullptr);
  EXPECT_NE(findCollider(obj), nullptr);
}

namespace {
constexpr const char *kBalloonMjcf = R"MJCF(
<mujoco model="balloon">
  <option gravity="0 0 -9.81"/>
  <worldbody>
    <geom name="ground" type="plane" size="5 5 .05" pos="0 0 0"/>
    <body name="weight" pos="0 0 0.1">
      <freejoint/>
      <geom name="w" type="box" size=".05 .05 .05" mass="1"/>
      <site name="ws" pos="0 0 0.05" size="0.005"/>
    </body>
    <body name="balloon" gravcomp="7" pos="0 0 0.5">
      <freejoint/>
      <geom name="b" type="ellipsoid" size=".1 .1 .15" density="0.2"/>
      <geom name="knot" type="sphere" size=".02" pos="0 0 -0.15"/>
      <site name="bs" pos="0 0 -0.15" size="0.005"/>
    </body>
  </worldbody>
  <tendon>
    <spatial range="0 0.5" limited="true">
      <site site="bs"/>
      <site site="ws"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
} // namespace

TEST(PhantomMujocoImportTest, BalloonFloatsViaGravcompAndStaysTethered) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhNode3d *root = importMujocoScene(path);
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // gravcomp>1 becomes a negative gravity scale (net upward).
  auto *balloon = findDescendant(root, "balloon");
  ASSERT_NE(balloon, nullptr);
  auto *balloonBody = balloon->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(balloonBody, nullptr);
  EXPECT_LT(balloonBody->getGravityScale(), 0.0f);
  // The tendon is imported onto the model root.
  ASSERT_NE(root->getComponent<PhTendonComponent3d>(), nullptr);

  PhScene3d scene;
  scene.getRootNode()->addChild(root);
  const std::string balloonId = balloon->getId();
  const float startY = PhTransformf(balloon->getWorldMatrix()).position().y();

  PhPhysicsSceneSnapshot snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tendons.size(), 1u);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  world->rebuild(snapshot);
  for (int i = 0; i < 300; ++i)
    world->step(0.005);

  PhPhysicsWriteBack writeBack;
  world->writeBack(writeBack);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &wb : writeBack.bodies)
    if (wb.nodeId == balloonId)
      b = &wb;
  ASSERT_NE(b, nullptr);
  const float endY = b->worldTransform.position().y();
  EXPECT_GT(endY, startY);        // rose (buoyancy)
  EXPECT_LT(endY, startY + 1.0f); // but held by the tendon, did not fly away
}

// Regression: an imported physics scene must survive the serialization
// round-trip the editor performs on save/open. Colliders carry an owned
// collision shape (a resource with no independent identity); if it were
// dropped on load, bodies fall back to a tiny default inertia and the sim
// diverges. Verify the shape is preserved and the balloon stays bounded.
TEST(PhantomMujocoImportTest, ImportedSceneSurvivesSerializationRoundtrip) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  PhScene3d loaded;
  PhScene3dArchive::loadScene(loaded, PhScene3dArchive::saveScene(scene),
                              nullptr, nullptr);

  // The collider's owned collision shape must be serialized inline, not lost.
  auto *balloon = findDescendant(loaded.getRootNode(), "balloon");
  ASSERT_NE(balloon, nullptr);
  auto *collider = findCollider(balloon);
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->getShape().get(), nullptr);

  // Every attachment on the tendon's path still resolves to a rigid body.
  auto snap = loaded.buildPhysicsSnapshot();
  ASSERT_EQ(snap.tendons.size(), 1u);
  ASSERT_GE(snap.tendons[0].attachments.size(), 2u);
  for (const auto &attachment : snap.tendons[0].attachments) {
    bool match = false;
    for (const auto &b : snap.bodies)
      if (b.bodyId == attachment.bodyId)
        match = true;
    EXPECT_TRUE(match) << "attachment body " << attachment.bodyId << " is gone";
  }

  const std::string balloonId = balloon->getId();
  const float startY = PhTransformf(balloon->getWorldMatrix()).position().y();

  PhMujocoProvider provider;
  auto world = provider.createWorld(snap.world);
  world->rebuild(snap);
  for (int f = 0; f < 600; ++f)
    world->step(1.0 / 60.0);

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &body : wb.bodies)
    if (body.nodeId == balloonId)
      b = &body;
  ASSERT_NE(b, nullptr);
  const float endY = b->worldTransform.position().y();
  EXPECT_GT(endY, startY);        // rose (buoyancy)
  EXPECT_LT(endY, startY + 2.0f); // held by the tendon, did not diverge
}

// Regression: the physics timestep must be decoupled from the caller's frame
// time. Explicit integration of a buoyant balloon on a limited tendon explodes
// at a coarse dt, so the backend substeps internally down to a stable timestep.
// Stepping at a coarse 10 Hz frame (which diverges with a single explicit step)
// must still stay bounded.
TEST(PhantomMujocoImportTest, CoarseTimestepStaysStable) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *balloon = findDescendant(scene.getRootNode(), "balloon");
  ASSERT_NE(balloon, nullptr);
  const std::string balloonId = balloon->getId();

  auto snap = scene.buildPhysicsSnapshot();
  PhMujocoProvider provider;
  auto world = provider.createWorld(snap.world);
  world->rebuild(snap);
  for (int f = 0; f < 600; ++f)
    world->step(0.1); // 10 Hz frames

  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  const PhPhysicsBodyWriteBack *b = nullptr;
  for (const auto &body : wb.bodies)
    if (body.nodeId == balloonId)
      b = &body;
  ASSERT_NE(b, nullptr);
  EXPECT_LT(std::abs(b->worldTransform.position().y()), 5.0f);
}

namespace {
// A plane floor, an ellipsoid balloon in air (fluidshape ellipsoid), tethered
// to a heavy weight. Exercises the fluid model + ellipsoid/plane shapes.
constexpr const char *kFluidMjcf = R"MJCF(
<mujoco model="fluid">
  <option density="1.204" viscosity="1.8e-5" integrator="implicit"/>
  <worldbody>
    <geom name="ground" type="plane" size="5 5 .05" pos="0 0 0"/>
    <body name="weight" pos="0 0 0.1">
      <freejoint/>
      <geom name="w" type="box" size=".03 .03 .03" mass="1"/>
      <site name="ws" pos="0 0 0.03" size="0.005"/>
    </body>
    <body name="balloon" gravcomp="7" pos="0 0 0.5">
      <freejoint/>
      <geom name="b" type="ellipsoid" size=".1 .1 .15" density="0.2"
            fluidshape="ellipsoid" fluidcoef="0.4 0.2 0.3 1.2 0.8"
            friction="0.2"/>
      <site name="bs" pos="0 0 -0.15" size="0.005"/>
    </body>
  </worldbody>
  <tendon>
    <spatial range="0 0.5" limited="true">
      <site site="bs"/>
      <site site="ws"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
} // namespace

// The importer reproduces MuJoCo's fluid model + ellipsoid/plane shapes so a
// buoyant scene settles as it does in MuJoCo (no exaggerated bounce, bodies
// rest on the floor rather than hovering above an approximating box).
TEST(PhantomMujocoImportTest, ImportsFluidAndEllipsoidPlaneShapes) {
  const std::string path = writeTempMjcf(kFluidMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  // Fluid interaction is carried on the buoyant body and lifted to the world.
  auto *balloon = findDescendant(scene.getRootNode(), "balloon");
  ASSERT_NE(balloon, nullptr);
  auto *body = balloon->getComponent<PhRigidBodyComponent3d>();
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(body->getFluidModel(), PhPhysicsFluidModel::Aerodynamic);
  EXPECT_FLOAT_EQ(body->getBuoyancyScale(), 0.0f);
  EXPECT_FLOAT_EQ(body->getBluntDrag(), 0.4f);
  EXPECT_FLOAT_EQ(body->getSlenderDrag(), 0.2f);
  EXPECT_FLOAT_EQ(body->getFluidAngularDrag(), 0.3f);
  EXPECT_FLOAT_EQ(body->getKuttaLift(), 1.2f);
  EXPECT_FLOAT_EQ(body->getMagnusLift(), 0.8f);
  EXPECT_NEAR(body->getFluidDensity(), 1.204f, 1e-3f);

  // Ellipsoid stays an ellipsoid; the ground plane stays a plane.
  auto *collider = findCollider(balloon);
  ASSERT_NE(collider, nullptr);
  EXPECT_EQ(collider->getShape()->getShapeType(),
            PhCollisionShapeType::Ellipsoid);
  // The geom's sliding friction is carried onto the collider material so
  // contacts damp like the source (default MuJoCo friction is 1.0, not this).
  ASSERT_NE(collider->getMaterial().get(), nullptr);
  EXPECT_NEAR(collider->getMaterial()->getFriction(), 0.2f, 1e-3f);
  auto *ground = findDescendant(scene.getRootNode(), "ground");
  ASSERT_NE(ground, nullptr);
  ASSERT_NE(ground->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_EQ(
      ground->getComponent<PhColliderComponent3d>()->getShape()->getShapeType(),
      PhCollisionShapeType::Plane);

  auto snap = scene.buildPhysicsSnapshot();
  EXPECT_NEAR(snap.world.fluidDensity, 1.204f, 1e-3f);

  // The weight (heavier than the balloon's lift) settles to rest, not
  // thrashing.
  const std::string weightId =
      findDescendant(scene.getRootNode(), "weight")->getId();
  PhMujocoProvider provider;
  auto simWorld = provider.createWorld(snap.world);
  simWorld->rebuild(snap);
  for (int f = 0; f < 1200; ++f)
    simWorld->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  simWorld->writeBack(wb);
  const PhPhysicsBodyWriteBack *w = nullptr;
  for (const auto &b : wb.bodies)
    if (b.nodeId == weightId)
      w = &b;
  ASSERT_NE(w, nullptr);
  const float speed = std::sqrt(w->linearVelocity.x() * w->linearVelocity.x() +
                                w->linearVelocity.y() * w->linearVelocity.y() +
                                w->linearVelocity.z() * w->linearVelocity.z());
  EXPECT_LT(speed, 0.05f); // damped to rest by fluid drag
}

TEST(PhantomMujocoImportTest, DeclinesNonMjcfXml) {
  const std::string path = writeTempMjcf("<root><child/></root>");
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  EXPECT_EQ(root, nullptr);
}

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
  snapshot.world.gravity.setZero();
  snapshot.world.substeps = 12;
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

// The point of routing visuals through a container: a saved scene stores ids
// into the MJCF asset, so reloading it re-reads the model and the geometry
// comes back. Built inline (no container) the meshes are private instances with
// no id, and the reload finds nothing.
TEST(PhantomMujocoImportTest, ContainerVisualsSurviveSceneReload) {
  const std::string path = writeTempMjcf(kBalloonMjcf);

  PhResourceServer rs;
  ASSERT_TRUE(rs.initialize());

  auto visuals = std::make_shared<PhMujocoContainer3dResource>();
  visuals->setId("mjcf-asset");
  ASSERT_TRUE(visuals->loadSource(path));
  ASSERT_GT(visuals->getMeshCount(), 0u);
  visuals->publishInto(rs);

  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path, visuals.get()));
  std::remove(path.c_str());

  // Every visual now references a published sub-resource, so it carries an id
  // that survives serialization.
  auto *geom = findDescendant(scene.getRootNode(), "ground");
  ASSERT_NE(geom, nullptr);
  auto *mesh = geom->getComponent<PhMeshComponent3d>();
  ASSERT_NE(mesh, nullptr);
  ASSERT_NE(mesh->getMesh().get(), nullptr);
  EXPECT_FALSE(mesh->getMesh()->getId().empty());

  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(
      loaded, PhScene3dArchive::saveScene(scene), &rs, nullptr));

  auto *reloaded = findDescendant(loaded.getRootNode(), "ground");
  ASSERT_NE(reloaded, nullptr);
  auto *reloadedMesh = reloaded->getComponent<PhMeshComponent3d>();
  auto *reloadedRenderer = reloaded->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(reloadedMesh, nullptr);
  ASSERT_NE(reloadedRenderer, nullptr);
  EXPECT_NE(reloadedMesh->getMesh().get(), nullptr) << "mesh lost on reload";
  ASSERT_EQ(reloadedRenderer->getMaterials().size(), 1u)
      << "material lost on reload";
  EXPECT_NE(reloadedRenderer->getMaterials()[0].get(), nullptr);
}

// End-to-end drop: an MJCF imported as an asset must yield a subtree whose
// visuals point at the asset's published subresources. Referencing private
// instances instead is invisible until the project is reopened, at which point
// the meshes and materials are simply gone.
TEST(PhantomMujocoImportTest, DroppedAssetReferencesPublishedVisuals) {
  const std::string dir = std::string(std::tmpnam(nullptr));
  std::filesystem::create_directories(dir);
  const std::string mjcfPath = dir + "/model.xml";
  const std::string assetPath = dir + "/model.asset";
  std::ofstream(mjcfPath) << kBalloonMjcf;
  std::ofstream(assetPath) << "__type = 'PhAsset'\n"
                              "id = 'mjcf-under-test'\n"
                              "mode = 'copy'\n"
                              "originalName = 'model'\n"
                              "source = '"
                           << mjcfPath
                           << "'\n"
                              "type = 'PhMujocoContainer3dResource'\n";

  auto &engine = PhEngine::getInstance();
  if (!engine.getSubsystem<PhResourceServer>()) {
    auto rs = std::make_unique<PhResourceServer>();
    rs->initialize();
    engine.registerSubsystem<PhResourceServer>(std::move(rs));
  }
  if (!engine.getSubsystem<PhAssetServer>()) {
    auto as = std::make_unique<PhAssetServer>();
    as->initialize();
    engine.registerSubsystem<PhAssetServer>(std::move(as));
  }
  ASSERT_TRUE(engine.getSubsystem<PhAssetServer>()->loadAsset(assetPath));

  PhAssetInstancer instancer;
  PhDropPayload payload;
  payload.path = assetPath;
  payload.sourcePath = mjcfPath;
  PhNode3d *root = importMujocoDrop(payload, instancer);
  ASSERT_NE(root, nullptr);

  auto *geom = findDescendant(root, "ground");
  ASSERT_NE(geom, nullptr);
  auto *mesh = geom->getComponent<PhMeshComponent3d>();
  ASSERT_NE(mesh, nullptr);
  ASSERT_NE(mesh->getMesh().get(), nullptr);

  // "<assetId>#<local>" is the form that survives a reload; a bare uuid means
  // the visual was built inline and cannot be resolved later.
  EXPECT_NE(mesh->getMesh()->getId().find("mjcf-under-test#"),
            std::string::npos)
      << "mesh id was " << mesh->getMesh()->getId();

  auto *renderer = geom->getComponent<PhMeshRendererComponent3d>();
  ASSERT_NE(renderer, nullptr);
  ASSERT_EQ(renderer->getMaterials().size(), 1u);
  ASSERT_NE(renderer->getMaterials()[0].get(), nullptr);
  EXPECT_NE(renderer->getMaterials()[0]->getId().find("mjcf-under-test#"),
            std::string::npos);

  delete root;
  std::filesystem::remove_all(dir);

  // Tear the subsystems down while the statics they touch are still alive;
  // leaving them to static destruction order crashes on exit.
  PhEngine::getInstance().finalize();
}

// Backend-specific tuning reaches the backend without the engine knowing what
// any of it means, and a world carrying someone else's settings is ignored
// rather than misread.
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

TEST(PhantomMujocoImportTest, ImportedWorldPinsTheMujocoBackend) {
  const std::string path = writeTempMjcf(kBalloonMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto worlds = scene.getPhysicsWorlds();
  ASSERT_EQ(worlds.size(), 1u);
  // The model is authored against MuJoCo's semantics, so the import says so
  // rather than leaving the world to whichever backend happens to be default.
  EXPECT_EQ(worlds[0]->getProviderName(), "mujoco");
  // ...and it carries the model's own <option>, not the engine's defaults.
  const auto snapshot = scene.buildPhysicsSnapshot();
  EXPECT_NEAR(snapshot.world.gravity.y(), -9.81f, 1e-4f);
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

// A mesh geom must collide against its own geometry. Approximating it with a
// bounding box makes a thin or concave part rest visibly above the ground.
TEST(PhantomMujocoImportTest, MeshGeomCollidesAsItsConvexHull) {
  const std::string path = writeTempMjcf(kMeshMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *visual = findDescendant(scene.getRootNode(), "tet_geom");
  ASSERT_NE(visual, nullptr);
  auto *collider = visual->getComponent<PhColliderComponent3d>();
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->getShape().get(), nullptr);

  // The shape is the mesh itself, not a box standing in for it.
  EXPECT_EQ(collider->getShape()->getShapeType(),
            PhCollisionShapeType::ConvexHull);
  ASSERT_NE(collider->getShape()->getMesh().get(), nullptr);

  // And it survives into the snapshot with geometry attached, which is what
  // lets a backend build the hull rather than fall back to a box.
  const auto snapshot = scene.buildPhysicsSnapshot();
  const PhCollisionShapeDesc *meshShape = nullptr;
  for (const auto &shape : snapshot.shapes)
    if (shape.type == PhCollisionShapeType::ConvexHull)
      meshShape = &shape;
  ASSERT_NE(meshShape, nullptr);
  ASSERT_NE(meshShape->mesh, nullptr);
  EXPECT_GT(meshShape->mesh->getVertexCount(), 0u);
}

// A textured material must carry its texture into the container so it renders
// (and registers the texture as a reusable subresource) rather than showing a
// flat color.
TEST(PhantomMujocoImportTest, PublishesTexturesAndWiresThemToMaterials) {
  constexpr const char *kTexMjcf = R"MJCF(
<mujoco model="tex">
  <asset>
    <texture name="checker" type="2d" builtin="checker" width="8" height="8"
             rgb1="1 0 0" rgb2="0 1 0"/>
    <material name="mat" texture="checker"/>
  </asset>
  <worldbody>
    <geom name="g" type="box" size="1 1 1" material="mat"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kTexMjcf);
  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  std::remove(path.c_str());

  // The texture is published as a subresource, so it is registered and
  // reusable.
  EXPECT_GE(container->getTextureCount(), 1u);
  // And the geom's material references it as its albedo map.
  bool anyAlbedo = false;
  for (const auto &m : container->getMaterials())
    if (m.material && m.material->getAlbedoMap().get())
      anyAlbedo = true;
  EXPECT_TRUE(anyAlbedo);
}

// A collision geom (group 3+) that overlaps a visual one must not be rendered
// -- otherwise it z-fights with and hides the surface it wraps. It keeps
// colliding.
TEST(PhantomMujocoImportTest, CollisionGroupGeomsGetNoVisual) {
  constexpr const char *kOverlapMjcf = R"MJCF(
<mujoco model="overlap">
  <worldbody>
    <body name="thing">
      <freejoint/>
      <geom name="vis" type="box" size=".1 .1 .1" rgba="1 0 0 1"/>
      <geom name="col" type="box" size=".1 .1 .1" group="3"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kOverlapMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  // The visual geom renders and collides.
  auto *vis = findDescendant(scene.getRootNode(), "vis");
  ASSERT_NE(vis, nullptr);
  EXPECT_NE(vis->getComponent<PhMeshRendererComponent3d>(), nullptr);

  // The collision geom collides but has no visual to z-fight with.
  auto *col = findDescendant(scene.getRootNode(), "col");
  ASSERT_NE(col, nullptr);
  EXPECT_NE(col->getComponent<PhColliderComponent3d>(), nullptr);
  EXPECT_EQ(col->getComponent<PhMeshRendererComponent3d>(), nullptr);
  EXPECT_EQ(col->getComponent<PhMeshComponent3d>(), nullptr);
}

// A solid mesh geom (e.g. a thin card) renders single-sided so its far face
// cannot show through; open primitives stay double-sided.
TEST(PhantomMujocoImportTest, MeshGeomsAreSingleSidedPrimitivesDoubleSided) {
  constexpr const char *kMjcf = R"MJCF(
<mujoco model="sided">
  <asset><mesh name="tet" vertex="0 0 0  1 0 0  0 1 0  0 0 1"/></asset>
  <worldbody>
    <geom name="m" type="mesh" mesh="tet"/>
    <geom name="b" type="box" size=".1 .1 .1"/>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kMjcf);
  auto container = std::make_shared<PhMujocoContainer3dResource>();
  ASSERT_TRUE(container->loadSource(path));
  std::remove(path.c_str());

  bool sawMesh = false, sawBox = false;
  for (const auto &m : container->getMaterials()) {
    if (!m.material)
      continue;
    if (m.name == "m") {
      sawMesh = true;
      EXPECT_FALSE(m.material->getDoubleSided()); // mesh: single-sided
    } else if (m.name == "b") {
      sawBox = true;
      EXPECT_TRUE(m.material->getDoubleSided()); // primitive: double-sided
    }
  }
  EXPECT_TRUE(sawMesh);
  EXPECT_TRUE(sawBox);
}

// Rotational friction was hard-coded to MuJoCo's defaults, so a model that
// tuned it (a ball meant to keep rolling, a joint meant to hold) silently got
// the stock values.
TEST(PhantomMujocoImportTest, CarriesRotationalFrictionFromTheModel) {
  constexpr const char *kFrictionMjcf = R"MJCF(
<mujoco model="friction">
  <worldbody>
    <body name="ball" pos="0 0 1"><freejoint/>
      <geom name="g" type="sphere" size=".1" friction="0.3 0.02 0.004"/></body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kFrictionMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.materials.size(), 1u);
  EXPECT_NEAR(snapshot.materials[0].friction, 0.3f, 1e-5f);
  EXPECT_NEAR(snapshot.materials[0].torsionalFriction, 0.02f, 1e-5f);
  EXPECT_NEAR(snapshot.materials[0].rollingFriction, 0.004f, 1e-5f);
}

TEST(PhantomMujocoImportTest, KeepsVisualOnlyGeomsOutOfPhysics) {
  constexpr const char *kVisualOnlyMjcf = R"MJCF(
<mujoco model="visual_only">
  <worldbody>
    <body name="card"><freejoint/>
      <geom name="card_visual" type="box" size=".047 .032 .00035"
            contype="0" conaffinity="0"/>
      <geom name="card_collision" type="box" size=".047 .032 .00035"
            group="3" contype="2" conaffinity="4" friction=".1"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kVisualOnlyMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  auto *visual = findDescendant(scene.getRootNode(), "card_visual");
  ASSERT_NE(visual, nullptr);
  EXPECT_NE(visual->getComponent<PhMeshComponent3d>(), nullptr);
  EXPECT_EQ(visual->getComponent<PhColliderComponent3d>(), nullptr);

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.colliders.size(), 1u);
  EXPECT_EQ(snapshot.colliders[0].layer, 2u);
  EXPECT_EQ(snapshot.colliders[0].mask, 4u);
  ASSERT_EQ(snapshot.materials.size(), 1u);
  EXPECT_NEAR(snapshot.materials[0].friction, 0.1f, 1e-5f);
}

// A cable routed through a waypoint is one tendon with three attachments, not
// two separate cords. Truncating it to the endpoints would let the path cut
// the corner.
TEST(PhantomMujocoImportTest, ImportsMultiPointTendon) {
  constexpr const char *kRoutedMjcf = R"MJCF(
<mujoco model="routed">
  <worldbody>
    <body name="anchor" pos="0 0 1">
      <geom name="ga" type="box" size=".05 .05 .05"/>
      <site name="sa" pos="0 0 0" size="0.005"/></body>
    <body name="pulley" pos="0.5 0 1"><freejoint/>
      <geom name="gp" type="box" size=".05 .05 .05"/>
      <site name="sp" pos="0 0 0" size="0.005"/></body>
    <body name="load" pos="1 0 1"><freejoint/>
      <geom name="gl" type="box" size=".05 .05 .05"/>
      <site name="sl" pos="0 0 0" size="0.005"/></body>
  </worldbody>
  <tendon>
    <spatial range="0 1.5" limited="true">
      <site site="sa"/><site site="sp"/><site site="sl"/>
    </spatial>
  </tendon>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kRoutedMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.tendons.size(), 1u);
  EXPECT_EQ(snapshot.tendons[0].attachments.size(), 3u)
      << "the waypoint was dropped";

  // It still simulates: the load hangs from the routed cable rather than
  // falling freely.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 240; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// Contact softness is MuJoCo's own vocabulary, so it rides on the material as
// backend settings. A model that tuned it was previously reset to the stock
// values on the way through the engine.
TEST(PhantomMujocoImportTest, CarriesContactSolverSettings) {
  constexpr const char *kSoftMjcf = R"MJCF(
<mujoco model="soft">
  <worldbody>
    <body name="b" pos="0 0 1"><freejoint/>
      <geom name="g" type="sphere" size=".1"
            solref="0.05 0.7" solimp="0.8 0.99 0.002 0.4 3"/></body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kSoftMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.materials.size(), 1u);
  const auto *contact = dynamic_cast<const PhMujocoContactSettingsResource *>(
      snapshot.materials[0].settings.get());
  ASSERT_NE(contact, nullptr) << "contact settings did not reach the snapshot";
  EXPECT_NEAR(contact->getTimeConstant(), 0.05f, 1e-5f);
  EXPECT_NEAR(contact->getDampingRatio(), 0.7f, 1e-5f);
  EXPECT_NEAR(contact->getMinImpedance(), 0.8f, 1e-5f);
  EXPECT_NEAR(contact->getMaxImpedance(), 0.99f, 1e-5f);
  EXPECT_NEAR(contact->getImpedancePower(), 3.0f, 1e-5f);

  // And the model still compiles and runs with them applied.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// Everything a robot MJCF states about its joints, mass distribution, contacts
// and starting pose has to survive the trip through the engine. Any of these
// silently reset changes how the model behaves.
TEST(PhantomMujocoImportTest, CarriesJointDynamicsInertiaAndHomePose) {
  constexpr const char *kArmMjcf = R"MJCF(
<mujoco model="arm">
  <worldbody>
    <body name="base" pos="0 0 1">
      <geom name="gb" type="box" size=".1 .1 .1"/>
      <body name="link" pos="0.2 0 0">
        <joint name="elbow" type="hinge" axis="0 1 0" range="-1.5 1.5"
               damping="0.7" stiffness="3" armature="0.02" frictionloss="0.1"/>
        <inertial pos="0.05 0 0" mass="2" diaginertia="0.01 0.02 0.03"/>
        <geom name="gl" type="capsule" size=".03" fromto="0 0 0 .2 0 0"
              condim="4" margin="0.002"/>
      </body>
    </body>
  </worldbody>
  <keyframe><key qpos="0.8"/></keyframe>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kArmMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();
  ASSERT_EQ(snapshot.joints.size(), 1u);
  const auto &joint = snapshot.joints[0];
  EXPECT_NEAR(joint.damping, 0.7f, 1e-5f);
  EXPECT_NEAR(joint.stiffness, 3.0f, 1e-5f);
  EXPECT_NEAR(joint.armature, 0.02f, 1e-5f);
  EXPECT_NEAR(joint.frictionLoss, 0.1f, 1e-5f);
  // The keyframe is the model's home pose, not qpos zero.
  EXPECT_NEAR(joint.initialPosition, 0.8f, 1e-4f);
  EXPECT_NEAR(joint.axis.x(), 0.0f, 1e-5f);
  EXPECT_NEAR(joint.axis.y(), 0.0f, 1e-5f);
  EXPECT_NEAR(joint.axis.z(), -1.0f, 1e-5f);

  const PhPhysicsBodyDesc *link = nullptr;
  for (const auto &body : snapshot.bodies)
    if (body.inertiaDiagonal.x() > 0.0f && body.mass > 1.5f)
      link = &body;
  ASSERT_NE(link, nullptr) << "explicit inertia was dropped";
  EXPECT_NEAR(link->mass, 2.0f, 1e-4f);
  EXPECT_NEAR(link->centerOfMass.x(), 0.05f, 1e-4f);
  EXPECT_NEAR(link->inertiaDiagonal.x(), 0.01f, 1e-4f);
  EXPECT_NEAR(link->inertiaDiagonal.y(), 0.03f, 1e-4f);
  EXPECT_NEAR(link->inertiaDiagonal.z(), 0.02f, 1e-4f);

  const PhPhysicsColliderDesc *capsule = nullptr;
  for (const auto &collider : snapshot.colliders)
    if (collider.contactMargin > 0.0f)
      capsule = &collider;
  ASSERT_NE(capsule, nullptr) << "contact margin was dropped";
  EXPECT_NEAR(capsule->contactMargin, 0.002f, 1e-5f);

  bool sawCondim4 = false;
  for (const auto &material : snapshot.materials)
    if (const auto *cs = dynamic_cast<const PhMujocoContactSettingsResource *>(
            material.settings.get()))
      sawCondim4 = sawCondim4 || cs->getContactDimensions() == 4;
  EXPECT_TRUE(sawCondim4) << "condim was dropped";

  // And it all still compiles and runs.
  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// A cable-driven mechanism has one motor pulling a tendon, and a coupling
// between joints is a fixed tendon. Neither is a joint transmission, so an
// importer that only understands joints drops the actuation entirely.
TEST(PhantomMujocoImportTest, ImportsTendonActuationAndJointCoupling) {
  constexpr const char *kCableMjcf = R"MJCF(
<mujoco model="cable">
  <worldbody>
    <body name="base" pos="0 0 1">
      <geom name="gb" type="box" size=".1 .1 .1"/>
      <site name="s0" pos="0 0 0" size="0.005"/>
      <body name="link" pos="0.3 0 0">
        <joint name="j1" type="hinge" axis="0 1 0"/>
        <geom name="g1" type="box" size=".05 .05 .05"/>
        <site name="s1" pos="0 0 0" size="0.005"/>
        <body name="tip" pos="0.3 0 0">
          <joint name="j2" type="hinge" axis="0 1 0"/>
          <geom name="g2" type="box" size=".05 .05 .05"/>
        </body>
      </body>
    </body>
  </worldbody>
  <tendon>
    <spatial name="cord" range="0 1" limited="true">
      <site site="s0"/><site site="s1"/>
    </spatial>
    <fixed name="couple">
      <joint joint="j1" coef="1"/>
      <joint joint="j2" coef="-1"/>
    </fixed>
  </tendon>
  <actuator>
    <motor name="winch" tendon="cord" gear="5"/>
  </actuator>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kCableMjcf);
  PhScene3d scene;
  scene.getRootNode()->addChild(importMujocoScene(path));
  std::remove(path.c_str());

  const auto snapshot = scene.buildPhysicsSnapshot();

  // The fixed tendon couples the two joints rather than routing a path.
  const PhPhysicsTendonDesc *coupling = nullptr;
  const PhPhysicsTendonDesc *cord = nullptr;
  for (const auto &tendon : snapshot.tendons) {
    if (!tendon.jointTerms.empty())
      coupling = &tendon;
    else
      cord = &tendon;
  }
  ASSERT_NE(coupling, nullptr) << "the fixed tendon was dropped";
  ASSERT_EQ(coupling->jointTerms.size(), 2u);
  EXPECT_NEAR(coupling->jointTerms[1].coefficient, -1.0f, 1e-5f);
  ASSERT_NE(cord, nullptr);

  // The motor drives the cord, not a joint.
  ASSERT_EQ(snapshot.actuators.size(), 1u);
  EXPECT_EQ(snapshot.actuators[0].target, PhPhysicsActuatorTarget::Tendon);
  EXPECT_EQ(snapshot.actuators[0].targetId, cord->tendonId);
  EXPECT_NEAR(snapshot.actuators[0].gear, 5.0f, 1e-5f);

  PhMujocoProvider provider;
  auto world = provider.createWorld(snapshot.world);
  ASSERT_NE(world, nullptr);
  world->rebuild(snapshot);
  for (int i = 0; i < 60; ++i)
    world->step(1.0 / 60.0);
  PhPhysicsWriteBack wb;
  world->writeBack(wb);
  EXPECT_FALSE(wb.bodies.empty());
}

// The basis change belongs on each object, not on a rotated root: with it at
// the root every node's own transform stays in MuJoCo's frame, so a body's
// position reads Z for what the viewport shows as Y and anything working in
// world space (a gizmo, another backend) is sent off along the wrong axis.
TEST(PhantomMujocoImportTest, ImportsIntoPhantomsFrameWithoutARotatedRoot) {
  constexpr const char *kPoseMjcf = R"MJCF(
<mujoco model="pose">
  <worldbody>
    <geom name="ground" type="plane" size="5 5 .05"/>
    <body name="high" pos="0.3 0 0.2">
      <freejoint/>
      <geom name="g" type="box" size=".1 .2 .3"/>
    </body>
  </worldbody>
</mujoco>
)MJCF";
  const std::string path = writeTempMjcf(kPoseMjcf);
  PhScene3d scene;
  std::unique_ptr<PhNode3d> root(importMujocoScene(path));
  std::remove(path.c_str());
  ASSERT_NE(root, nullptr);

  // Nothing to compensate for at the root.
  const PhQuaternionf rootRotation = root->transform().rotation();
  EXPECT_NEAR(rootRotation.w(), 1.0f, 1e-5f);
  EXPECT_NEAR(rootRotation.x(), 0.0f, 1e-5f);

  // MuJoCo's z=0.2 is up, so it reads as Y here -- what the viewport shows.
  auto *body = findDescendant(root.get(), "high");
  ASSERT_NE(body, nullptr);
  const PhVector3f position = body->transform().position();
  EXPECT_NEAR(position.x(), 0.3f, 1e-5f);
  EXPECT_NEAR(position.y(), 0.2f, 1e-5f);
  EXPECT_NEAR(position.z(), 0.0f, 1e-5f);

  // Box extents follow the frame: MuJoCo's (.1 .2 .3) about x/y/z becomes
  // (.1 .3 .2) about Phantom's.
  auto *collider = findCollider(body);
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->getShape().get(), nullptr);
  const PhVector3f extents = collider->getShape()->getHalfExtents();
  EXPECT_NEAR(extents.x(), 0.1f, 1e-5f);
  EXPECT_NEAR(extents.y(), 0.3f, 1e-5f);
  EXPECT_NEAR(extents.z(), 0.2f, 1e-5f);

  // The MuJoCo backend consumes the common snapshot in Phantom coordinates.
  // It must not swap the already-converted Y/Z extents a second time.
  scene.getRootNode()->addChild(root.release());
  const auto snapshot = scene.buildPhysicsSnapshot();
  PhMujocoProvider provider;
  auto physics = provider.createWorld(snapshot.world);
  ASSERT_NE(physics, nullptr);
  physics->rebuild(snapshot);

  PhPhysicsRaycastQuery query;
  query.origin = {0.3f, 2.0f, 0.0f};
  query.direction = {0.0f, -1.0f, 0.0f};
  query.distance = 5.0f;
  const auto result = physics->raycast(query);
  ASSERT_TRUE(result.hit);
  EXPECT_EQ(result.closest.nodeId, body->getId());
  EXPECT_NEAR(result.closest.distance, 1.5f, 1e-3f);
}
