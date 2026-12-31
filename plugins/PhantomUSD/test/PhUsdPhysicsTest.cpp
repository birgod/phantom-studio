#include <codec/3d/Ph3dCodec.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhPhysicsMaterialResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include "PhUsdTestFiles.hpp"
#include <PhUsdReader.hpp>

#include <algorithm>
#include <numbers>
#include <string>

#include <gtest/gtest.h>

namespace {

using Physics = Ph3dDecodePhysics;

const std::string kMetres = R"((
    metersPerUnit = 1
    upAxis = "Y"
)
)";
const std::string kCentimetresZUp = R"((
    metersPerUnit = 0.01
    upAxis = "Z"
)
)";

Ph3dDecodeResult read(const std::string &path) {
  Ph3dDecodeResult result;
  EXPECT_TRUE(phUsdRead(path, {}, result));
  return result;
}

int nodeOf(const Ph3dDecodeResult &result, const std::string &name) {
  for (size_t i = 0; i < result.nodes.size(); ++i)
    if (result.nodes[i].name == name)
      return static_cast<int>(i);
  return -1;
}

const Physics::Body *bodyOf(const Ph3dDecodeResult &result,
                            const std::string &name) {
  const int node = nodeOf(result, name);
  for (const Physics::Body &body : result.physics.bodies)
    if (node >= 0 && body.node == node)
      return &body;
  return nullptr;
}

const Physics::Joint *jointOf(const Ph3dDecodeResult &result,
                              const std::string &name) {
  for (const Physics::Joint &joint : result.physics.joints)
    if (joint.name == name)
      return &joint;
  return nullptr;
}

void expectNear(const PhVector3f &a, const PhVector3f &b, float within) {
  EXPECT_NEAR(a.x(), b.x(), within);
  EXPECT_NEAR(a.y(), b.y(), within);
  EXPECT_NEAR(a.z(), b.z(), within);
}

PhNode3d *find(const PhNode3d &node, const std::string &name) {
  for (PhNode3d *child : node.children()) {
    if (child->name() == name)
      return child;
    if (PhNode3d *found = find(*child, name))
      return found;
  }
  return nullptr;
}

// A prim that falls, with what else it says.
std::string falling(const std::string &type, const std::string &name,
                    const std::string &rest) {
  return "def " + type + " \"" + name + R"(" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI", "PhysicsCollisionAPI", "PhysicsMassAPI"]
)
{
)" + rest +
         "\n}\n";
}

} // namespace

// Its measures have its scale in them, and are in metres with Y up.
TEST(PhUsdPhysics, AShapeIsAsLargeAsItIsDrawn) {
  PhUsdTestFiles files;
  const auto result =
      read(files.usda("a.usda", kCentimetresZUp + falling("Cube", "Box", R"(
    double size = 100
    double3 xformOp:translate = (0, 0, 300)
    float3 xformOp:scale = (1, 2, 3)
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:scale"]
)")));
  ASSERT_EQ(result.physics.colliders.size(), 1u);
  const Physics::Shape &shape =
      result.physics.shapes[result.physics.colliders[0].shape];
  EXPECT_EQ(shape.type, PhCollisionShapeType::Box);
  expectNear(shape.halfExtents, {0.5f, 1.5f, 1.0f}, 1e-5f);
  const Physics::Body *body = bodyOf(result, "Box");
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(body->motion, PhPhysicsBodyMotion::Dynamic);
  // Six cubic metres of what weighs as water.
  EXPECT_NEAR(body->mass, 6000.0f, 1.0f);
  EXPECT_FALSE(result.physics.gravity);
}

TEST(PhUsdPhysics, AMassSaidIsTheMass) {
  PhUsdTestFiles files;
  const auto result =
      read(files.usda("a.usda", kMetres + falling("Sphere", "Ball", R"(
    double radius = 0.5
    float physics:mass = 3
    point3f physics:centerOfMass = (0, 0, 0.25)
    float3 physics:diagonalInertia = (1, 2, 3)
    vector3f physics:velocity = (1, 2, 3)
    vector3f physics:angularVelocity = (180, 0, 90)
)")));
  const Physics::Body *body = bodyOf(result, "Ball");
  ASSERT_NE(body, nullptr);
  EXPECT_FLOAT_EQ(body->mass, 3.0f);
  expectNear(body->centerOfMass, {0, 0, -0.25f}, 1e-5f);
  expectNear(body->inertiaDiagonal, {1, 2, 3}, 1e-4f);
  expectNear(body->linearVelocity, {1, 2, -3}, 1e-5f);
  // What turns goes the other way round in the engine's frame.
  constexpr float kPi = std::numbers::pi_v<float>;
  expectNear(body->angularVelocity, {-kPi, 0, kPi / 2}, 1e-4f);
}

TEST(PhUsdPhysics, WhatIsRoundStandsAlongItsAxis) {
  PhUsdTestFiles files;
  const auto result =
      read(files.usda("a.usda", kMetres + falling("Capsule", "Pill", R"(
    uniform token axis = "X"
    double radius = 0.25
    double height = 1
)")));
  ASSERT_EQ(result.physics.colliders.size(), 1u);
  const Physics::Collider &collider = result.physics.colliders[0];
  const Physics::Shape &shape = result.physics.shapes[collider.shape];
  EXPECT_EQ(shape.type, PhCollisionShapeType::Capsule);
  EXPECT_FLOAT_EQ(shape.radius, 0.25f);
  EXPECT_FLOAT_EQ(shape.height, 1.5f); // the engine's is from end to end
  const PhVector3f along = collider.rotation * PhVector3f(0, 1, 0);
  EXPECT_NEAR(std::abs(along.x()), 1.0f, 1e-5f);
}

// What stands about without a body never moves, and is where it is even when
// it is not drawn.
TEST(PhUsdPhysics, AColliderAloneStandsStill) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Xform "Room"
{
    double3 xformOp:translate = (0, 5, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]
    def Mesh "Wall" (
        prepend apiSchemas = ["PhysicsCollisionAPI", "PhysicsMeshCollisionAPI"]
    )
    {
        token visibility = "invisible"
        uniform token physics:approximation = "none"
        int[] faceVertexCounts = [3]
        int[] faceVertexIndices = [0, 1, 2]
        point3f[] points = [(0, 0, 0), (1, 0, 0), (0, 1, 0)]
        double3 xformOp:scale = (2, 2, 2)
        uniform token[] xformOpOrder = ["xformOp:scale"]
    }
}
)"));
  const Physics::Body *body = bodyOf(result, "Wall");
  ASSERT_NE(body, nullptr);
  EXPECT_EQ(body->motion, PhPhysicsBodyMotion::Static);
  EXPECT_EQ(result.nodes[body->node].parent, nodeOf(result, "Room"));
  ASSERT_EQ(result.physics.colliders.size(), 1u);
  const Physics::Collider &collider = result.physics.colliders[0];
  EXPECT_EQ(collider.node, body->node);
  const Physics::Shape &shape = result.physics.shapes[collider.shape];
  EXPECT_EQ(shape.type, PhCollisionShapeType::TriangleMesh);
  ASSERT_GE(shape.primitive, 0);
  const auto &corners = result.primitives[shape.primitive].mesh.vertices;
  ASSERT_EQ(corners.size(), 3u);
  // As large as it stands.
  float farthest = 0.0f;
  for (const Ph3dDecodeVertex &corner : corners)
    farthest = std::max(farthest, corner.position.x());
  EXPECT_FLOAT_EQ(farthest, 2.0f);
  EXPECT_TRUE(result.nodes[body->node].primitives.empty());
}

// The parts of a body collide as one with it, where they are in it.
TEST(PhUsdPhysics, PartsOfABodyAreItsColliders) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Xform "Hammer" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI"]
)
{
    double3 xformOp:scale = (2, 2, 2)
    uniform token[] xformOpOrder = ["xformOp:scale"]
    def Sphere "Head" (
        prepend apiSchemas = ["PhysicsCollisionAPI"]
    )
    {
        double radius = 0.5
        double3 xformOp:translate = (0, 1, 0)
        uniform token[] xformOpOrder = ["xformOp:translate"]
    }
}
)"));
  EXPECT_EQ(result.physics.bodies.size(), 1u);
  ASSERT_EQ(result.physics.colliders.size(), 1u);
  const Physics::Collider &collider = result.physics.colliders[0];
  // The body leaves its node's scale out, so that its collider has it.
  EXPECT_EQ(collider.node, nodeOf(result, "Hammer"));
  expectNear(collider.position, {0, 2, 0}, 1e-5f);
  EXPECT_FLOAT_EQ(result.physics.shapes[collider.shape].radius, 1.0f);

  // And no larger in a scene, unless it is made so there.
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadFromFile((files.root() / "a.usda").generic_string()));
  PhScene3d scene;
  scene.rootNode()->addComponent(std::make_shared<PhPhysicsWorldComponent3d>());
  PhNode3d *hammer =
      scene.rootNode()->addChild(PhScene3dArchive::instantiateContainer(model));
  for (const float size : {1.0f, 3.0f}) {
    hammer->transform().setScale(PhVector3f(size, size, size));
    const PhPhysicsSceneSnapshot told = scene.buildPhysicsSnapshot();
    ASSERT_EQ(told.shapes.size(), 1u);
    EXPECT_NEAR(told.shapes[0].radius, size, 1e-3f);
    expectNear(told.colliders.at(0).localTransform.position(), {0, 2 * size, 0},
               1e-3f);
  }
}

namespace {

const std::string kArm = R"(
def Cube "Base" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI", "PhysicsCollisionAPI"]
)
{
    double size = 1
}
def Cube "Arm" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI", "PhysicsCollisionAPI"]
)
{
    double size = 1
    double3 xformOp:translate = (2, 0, 0)
    uniform token[] xformOpOrder = ["xformOp:translate"]
}
)";

} // namespace

TEST(PhUsdPhysics, AHingeTurnsAboutItsAxisAsFarAsItMay) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + kArm + R"(
def PhysicsRevoluteJoint "Elbow" (
    prepend apiSchemas = ["PhysicsDriveAPI:angular"]
)
{
    rel physics:body0 = </Base>
    rel physics:body1 = </Arm>
    uniform token physics:axis = "Z"
    point3f physics:localPos0 = (1, 0, 0)
    point3f physics:localPos1 = (-1, 0, 0)
    float physics:lowerLimit = -90
    float physics:upperLimit = 45
    float drive:angular:physics:stiffness = 10
    float drive:angular:physics:damping = 1
    float drive:angular:physics:targetPosition = 30
    float drive:angular:physics:maxForce = 7
}
)"));
  const Physics::Joint *joint = jointOf(result, "Elbow");
  ASSERT_NE(joint, nullptr);
  EXPECT_EQ(joint->type, PhPhysicsJointType::Hinge);
  EXPECT_EQ(result.physics.bodies[joint->body].node, nodeOf(result, "Arm"));
  EXPECT_EQ(result.physics.bodies[joint->to].node, nodeOf(result, "Base"));
  expectNear(joint->anchor, {-1, 0, 0}, 1e-5f);
  expectNear(joint->axis, {0, 0, 1}, 1e-5f);
  constexpr float kPi = std::numbers::pi_v<float>;
  EXPECT_NEAR(joint->lowerLimit, -kPi / 2, 1e-5f);
  EXPECT_NEAR(joint->upperLimit, kPi / 4, 1e-5f);
  ASSERT_TRUE(joint->drive);
  EXPECT_NEAR(joint->drive->target, kPi / 6, 1e-5f);
  EXPECT_NEAR(joint->drive->stiffness, 10 * 180 / kPi, 1e-2f);
  EXPECT_NEAR(joint->drive->damping, 180 / kPi, 1e-3f);
  EXPECT_FLOAT_EQ(joint->drive->maxForce, 7.0f);
}

// A joint that already stands turned says how far.
// Its limits and its drive's target are from where it stands.
TEST(PhUsdPhysics, AJointCountsFromWhereItStands) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + R"(
def Cube "Base" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI"]
)
{
}
def Cube "Arm" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI"]
)
{
    double3 xformOp:translate = (0, 3, 0)
    float xformOp:rotateY = 30
    uniform token[] xformOpOrder = ["xformOp:translate", "xformOp:rotateY"]
}
def PhysicsRevoluteJoint "Turn"
{
    rel physics:body0 = </Base>
    rel physics:body1 = </Arm>
    uniform token physics:axis = "Y"
    float physics:lowerLimit = -30
    float physics:upperLimit = 60
}
def PhysicsPrismaticJoint "Lift" (
    prepend apiSchemas = ["PhysicsDriveAPI:linear"]
)
{
    float physics:lowerLimit = 1
    float physics:upperLimit = 5
    float drive:linear:physics:stiffness = 10
    float drive:linear:physics:targetPosition = 4
    rel physics:body0 = </Base>
    rel physics:body1 = </Arm>
    uniform token physics:axis = "Y"
}
)"));
  const Physics::Joint *turn = jointOf(result, "Turn");
  const Physics::Joint *lift = jointOf(result, "Lift");
  ASSERT_NE(turn, nullptr);
  ASSERT_NE(lift, nullptr);
  constexpr float kPi = std::numbers::pi_v<float>;
  EXPECT_NEAR(turn->lowerLimit, -kPi / 3, 1e-4f);
  EXPECT_NEAR(turn->upperLimit, kPi / 6, 1e-4f);
  expectNear(turn->axis, {0, -1, 0}, 1e-5f); // the mirror's other way round
  EXPECT_EQ(lift->type, PhPhysicsJointType::Slider);
  EXPECT_NEAR(lift->lowerLimit, -2.0f, 1e-4f);
  EXPECT_NEAR(lift->upperLimit, 2.0f, 1e-4f);
  ASSERT_TRUE(lift->drive);
  EXPECT_NEAR(lift->drive->target, 1.0f, 1e-4f);
  expectNear(lift->axis, {0, 1, 0}, 1e-5f);
}

// Without a second body it holds on to the world; with the body first, the
// axis is the other way so that it counts the same.
TEST(PhUsdPhysics, AJointToNothingHoldsOnToTheWorld) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + kArm + R"(
def PhysicsRevoluteJoint "Pivot"
{
    rel physics:body0 = </Arm>
    uniform token physics:axis = "Z"
    point3f physics:localPos0 = (0, 1, 0)
    point3f physics:localPos1 = (2, 1, 0)
}
def PhysicsFixedJoint "Weld"
{
    rel physics:body1 = </Base>
}
)"));
  const Physics::Joint *pivot = jointOf(result, "Pivot");
  ASSERT_NE(pivot, nullptr);
  EXPECT_EQ(result.physics.bodies[pivot->body].node, nodeOf(result, "Arm"));
  EXPECT_EQ(result.physics.bodies[pivot->to].motion,
            PhPhysicsBodyMotion::Static);
  expectNear(pivot->anchor, {0, 1, 0}, 1e-5f);
  expectNear(pivot->axis, {0, 0, -1}, 1e-5f);
  EXPECT_FLOAT_EQ(pivot->lowerLimit, pivot->upperLimit);
  const Physics::Joint *weld = jointOf(result, "Weld");
  ASSERT_NE(weld, nullptr);
  EXPECT_EQ(weld->type, PhPhysicsJointType::Fixed);
  EXPECT_EQ(weld->to, pivot->to);
}

// In the units of the file: here centimetres and kilograms.
TEST(PhUsdPhysics, AJointGivesWayToWhatItCannotTake) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kCentimetresZUp + kArm + R"(
def PhysicsFixedJoint "Weld"
{
    rel physics:body0 = </Base>
    rel physics:body1 = </Arm>
    float physics:breakForce = 5000
    float physics:breakTorque = 20000
}
def PhysicsFixedJoint "Strong"
{
    rel physics:body0 = </Base>
    rel physics:body1 = </Arm>
}
)"));
  const Physics::Joint *weld = jointOf(result, "Weld");
  const Physics::Joint *strong = jointOf(result, "Strong");
  ASSERT_TRUE(weld && strong);
  EXPECT_NEAR(weld->breakForce, 50.0f, 1e-3f);
  EXPECT_NEAR(weld->breakTorque, 2.0f, 1e-4f);
  EXPECT_EQ(strong->breakForce, 0.0f);
  EXPECT_EQ(strong->breakTorque, 0.0f);
}

// A door passes the frame it hangs on, unless the file has them meet.
TEST(PhUsdPhysics, AJointKeepsItsPartsApart) {
  PhUsdTestFiles files;
  const auto door = [&](const std::string &name, const std::string &rest) {
    return read(files.usda(name, kMetres + R"(
def Cube "Frame" (
    prepend apiSchemas = ["PhysicsCollisionAPI"]
)
{
}
def Cube "Door" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI", "PhysicsCollisionAPI"]
)
{
}
def PhysicsRevoluteJoint "Hinge"
{
    rel physics:body0 = </Frame>
    rel physics:body1 = </Door>
)" + rest + "}\n"));
  };
  const auto apart = door("a.usda", "");
  const Physics::Body *body = bodyOf(apart, "Door");
  ASSERT_NE(body, nullptr);
  ASSERT_EQ(body->passes.size(), 1u);
  EXPECT_EQ(apart.physics.bodies[body->passes[0]].node, nodeOf(apart, "Frame"));

  const auto meeting =
      door("b.usda", "    bool physics:collisionEnabled = true\n");
  ASSERT_NE(bodyOf(meeting, "Door"), nullptr);
  EXPECT_TRUE(bodyOf(meeting, "Door")->passes.empty());
}

// A joint of six ways is what its limits leave.
TEST(PhUsdPhysics, LimitsMakeAJointWhatItIs) {
  PhUsdTestFiles files;
  const auto joint = [](const std::string &name,
                        const std::vector<std::string> &locked,
                        const std::string &rest = "") {
    std::string apis;
    std::string limits;
    for (const std::string &way : locked) {
      apis +=
          (apis.empty() ? "\"" : ", \"") + ("PhysicsLimitAPI:" + way + "\"");
      limits += "    float limit:" + way +
                ":physics:low = 1\n    float limit:" + way +
                ":physics:high = -1\n";
    }
    // An empty list is no list.
    return "def PhysicsJoint \"" + name + "\"" +
           (apis.empty() ? std::string()
                         : " (\n    prepend apiSchemas = [" + apis + "]\n)") +
           "\n{\n    rel physics:body0 = </Base>\n" +
           "    rel physics:body1 = </Arm>\n" + limits + rest + "}\n";
  };
  const auto result = read(files.usda(
      "a.usda",
      kMetres + kArm +
          joint("Weld",
                {"transX", "transY", "transZ", "rotX", "rotY", "rotZ"}) +
          joint("Socket", {"transX", "transY", "transZ"}) +
          joint("Rail", {"transY", "transZ", "rotX", "rotY", "rotZ"}) +
          joint("Free", {})));
  ASSERT_NE(jointOf(result, "Weld"), nullptr);
  EXPECT_EQ(jointOf(result, "Weld")->type, PhPhysicsJointType::Fixed);
  ASSERT_NE(jointOf(result, "Socket"), nullptr);
  EXPECT_EQ(jointOf(result, "Socket")->type, PhPhysicsJointType::Ball);
  ASSERT_NE(jointOf(result, "Rail"), nullptr);
  EXPECT_EQ(jointOf(result, "Rail")->type, PhPhysicsJointType::Slider);
  expectNear(jointOf(result, "Rail")->axis, {1, 0, 0}, 1e-5f);
  EXPECT_EQ(result.physics.joints.size(), 3u);
}

TEST(PhUsdPhysics, GroupsAndPairsKeepApart) {
  PhUsdTestFiles files;
  const auto result = read(files.usda("a.usda", kMetres + kArm + R"(
def Cube "Third" (
    prepend apiSchemas = ["PhysicsRigidBodyAPI", "PhysicsCollisionAPI", "PhysicsFilteredPairsAPI"]
)
{
    rel physics:filteredPairs = </Base>
}
def PhysicsCollisionGroup "A" (
    prepend apiSchemas = ["CollectionAPI:colliders"]
)
{
    rel collection:colliders:includes = </Base>
    rel physics:filteredGroups = </B>
}
def PhysicsCollisionGroup "B" (
    prepend apiSchemas = ["CollectionAPI:colliders"]
)
{
    rel collection:colliders:includes = </Arm>
}
)"));
  const auto colliderOf = [&](const std::string &name) {
    for (const Physics::Collider &collider : result.physics.colliders)
      if (collider.node == nodeOf(result, name))
        return collider;
    return Physics::Collider();
  };
  const auto meets = [&](const std::string &a, const std::string &b) {
    const auto first = colliderOf(a);
    const auto second = colliderOf(b);
    return (first.layer & second.mask) && (second.layer & first.mask);
  };
  EXPECT_FALSE(meets("Base", "Arm"));
  EXPECT_TRUE(meets("Base", "Third"));
  EXPECT_TRUE(meets("Arm", "Third"));
  const Physics::Body *third = bodyOf(result, "Third");
  ASSERT_NE(third, nullptr);
  ASSERT_EQ(third->passes.size(), 1u);
  EXPECT_EQ(result.physics.bodies[third->passes[0]].node,
            nodeOf(result, "Base"));
}

// Placed in a scene, the model has the components.
TEST(PhUsdPhysics, APlacedModelHasItsBodiesAndJoints) {
  PhUsdTestFiles files;
  const std::string path = files.usda("a.usda", kCentimetresZUp + kArm + R"(
def PhysicsScene "Physics"
{
    vector3f physics:gravityDirection = (0, 0, -1)
    float physics:gravityMagnitude = 500
}
def Material "Rubber" (
    prepend apiSchemas = ["PhysicsMaterialAPI"]
)
{
    float physics:dynamicFriction = 0.9
    float physics:restitution = 0.4
}
def Cube "Ground" (
    prepend apiSchemas = ["PhysicsCollisionAPI", "MaterialBindingAPI"]
)
{
    rel material:binding:physics = </Rubber>
}
def PhysicsPrismaticJoint "Rail" (
    prepend apiSchemas = ["PhysicsDriveAPI:linear"]
)
{
    rel physics:body0 = </Base>
    rel physics:body1 = </Arm>
    uniform token physics:axis = "X"
    float physics:lowerLimit = 0
    float physics:upperLimit = 50
    float drive:linear:physics:damping = 4
    float drive:linear:physics:targetVelocity = 25
}
)");
  PhSceneContainer3dResource model;
  ASSERT_TRUE(model.loadFromFile(path));
  const auto root = PhScene3dArchive::instantiateContainer(model);
  ASSERT_NE(root, nullptr);

  const auto *world = root->getComponent<PhPhysicsWorldComponent3d>();
  ASSERT_NE(world, nullptr);
  expectNear(world->gravity(), {0, -5, 0}, 1e-4f);

  PhNode3d *ground = find(*root, "Ground");
  ASSERT_NE(ground, nullptr);
  const auto *collider = ground->getComponent<PhColliderComponent3d>();
  ASSERT_NE(collider, nullptr);
  ASSERT_NE(collider->shape().get(), nullptr);
  expectNear(collider->shape()->halfExtents(), {0.01f, 0.01f, 0.01f}, 1e-6f);
  ASSERT_NE(collider->material().get(), nullptr);

  PhNode3d *arm = find(*root, "Arm");
  ASSERT_NE(arm, nullptr);
  auto *joint = arm->getComponent<PhJointComponent3d>();
  ASSERT_NE(joint, nullptr);
  EXPECT_EQ(joint->connectedBody().get(),
            find(*root, "Base")->getComponent<PhRigidBodyComponent3d>());
  // Of which it stands two centimetres along already.
  EXPECT_NEAR(joint->upperLimit(), 0.48f, 1e-5f);
  const auto *drive = arm->getComponent<PhActuatorComponent3d>();
  ASSERT_NE(drive, nullptr);
  EXPECT_EQ(drive->targetJoint().get(), joint);
  EXPECT_EQ(drive->actuatorType(), PhPhysicsActuatorType::Velocity);
  EXPECT_NEAR(drive->control(), 0.25f, 1e-5f);
  EXPECT_FLOAT_EQ(drive->gain(), 4.0f);

  // Its joint is to the other body also after it is saved.
  const auto again =
      PhScene3dArchive::instantiateNode(PhScene3dArchive::saveNode(*root));
  ASSERT_NE(again, nullptr);
  EXPECT_EQ(find(*again, "Arm")
                ->getComponent<PhJointComponent3d>()
                ->connectedBody()
                .get(),
            find(*again, "Base")->getComponent<PhRigidBodyComponent3d>());
}
