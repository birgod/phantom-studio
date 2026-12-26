#include <core/PhMesh3d.hpp>
#include <math/PhQuaternion.hpp>
#include <resource/3d/PhCollisionShapeResource.hpp>
#include <resource/3d/PhMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/physics/PhActuatorComponent3d.hpp>
#include <scene/3d/components/physics/PhColliderComponent3d.hpp>
#include <scene/3d/components/physics/PhJointComponent3d.hpp>
#include <scene/3d/components/physics/PhJointCouplingComponent3d.hpp>
#include <scene/3d/components/physics/PhRigidBodyComponent3d.hpp>
#include <scene/3d/components/physics/PhRobotComponent3d.hpp>
#include <PhRosAxes.hpp>
#include <PhRosTfComponent3d.hpp>
#include <PhUrdfDeviceResource.hpp>
#include <PhUrdfImportCommand.hpp>
#include <PhUrdfImporter.hpp>
#include <PhUrdfModel.hpp>
#include <PhUrdfPaths.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <numbers>
#include <string>

#include <gtest/gtest.h>

// URDF is read without ROS: these run on any machine the plugin builds on.

namespace fs = std::filesystem;

namespace {

constexpr float kHalfPi = std::numbers::pi_v<float> / 2.0f;

// A folder of files for one test, gone afterwards.
class TempTree {
public:
  TempTree() {
    _root =
        fs::temp_directory_path() /
        ("phantom_urdf_" +
         std::string(
             testing::UnitTest::GetInstance()->current_test_info()->name()));
    fs::remove_all(_root);
    fs::create_directories(_root);
  }
  ~TempTree() {
    std::error_code ec;
    fs::remove_all(_root, ec);
  }
  fs::path write(const fs::path &relative, const std::string &text) const {
    const fs::path path = _root / relative;
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
    return path;
  }
  const fs::path &root() const { return _root; }

private:
  fs::path _root;
};

std::string packageXml(const std::string &name) {
  return "<?xml version=\"1.0\"?>\n<package format=\"3\"><name>" + name +
         "</name><version>0.0.0</version></package>\n";
}

// One triangle at the link's unit axes: forward, left, up.
constexpr const char *kAxesObj = "v 1 0 0\nv 0 1 0\nv 0 0 1\nf 1 2 3\n";

PhNode3d *findDescendant(PhNode3d *node, const std::string &name) {
  if (!node)
    return nullptr;
  if (node->name() == name)
    return node;
  for (auto *child : node->children())
    if (auto *found = findDescendant(child, name))
      return found;
  return nullptr;
}

// Exclusions are stated on either body of a pair.
bool excluded(const PhRigidBodyComponent3d &a,
              const PhRigidBodyComponent3d &b) {
  const auto names = [](const PhRigidBodyComponent3d &from,
                        const PhRigidBodyComponent3d &to) {
    const auto &list = from.collisionExclusions();
    return std::find(list.begin(), list.end(), to.id()) != list.end();
  };
  return names(a, b) || names(b, a);
}

std::vector<PhVector3f> positionsOf(const PhMesh3d &mesh) {
  std::vector<PhVector3f> positions;
  const auto *vertices =
      reinterpret_cast<const PhMesh3d::Vertex *>(mesh.vertexData().data());
  for (uint32_t i = 0; i < mesh.vertexCount(); ++i)
    positions.push_back(vertices[i].position);
  return positions;
}

bool containsPoint(const std::vector<PhVector3f> &points,
                   const PhVector3f &point) {
  for (const auto &p : points)
    if (p.isApprox(point, 1e-5f))
      return true;
  return false;
}

} // namespace

TEST(Urdf, ParsesLinksJointsAndMaterials) {
  const std::string xml = R"(<?xml version="1.0"?>
<robot name="arm">
  <material name="blue"><color rgba="0 0 1 1"/></material>
  <link name="base">
    <inertial>
      <origin xyz="0 0 0.1" rpy="0 0 0"/>
      <mass value="2.5"/>
      <inertia ixx="1" ixy="0.1" ixz="0" iyy="2" iyz="0" izz="3"/>
    </inertial>
    <visual><geometry><box size="1 2 3"/></geometry><material name="blue"/></visual>
    <visual>
      <geometry><cylinder radius="0.5" length="2"/></geometry>
      <material name="red"><color rgba="1 0 0 0.5"/></material>
    </visual>
    <collision><geometry><sphere radius="0.25"/></geometry></collision>
  </link>
  <link name="upper"/>
  <link name="finger"/>
  <joint name="shoulder" type="revolute">
    <parent link="base"/><child link="upper"/>
    <origin xyz="0 0 1" rpy="0 0 1.5707963"/>
    <axis xyz="0 0 2"/>
    <limit lower="-1" upper="1" effort="10" velocity="2"/>
    <dynamics damping="0.3" friction="0.1"/>
  </joint>
  <joint name="grip" type="prismatic">
    <parent link="upper"/><child link="finger"/>
    <mimic joint="shoulder" multiplier="0.5" offset="0.1"/>
  </joint>
  <transmission name="ignored"/>
</robot>)";
  PhUrdfRobot robot;
  std::string error;
  ASSERT_TRUE(parseUrdf(xml, robot, &error)) << error;

  EXPECT_EQ(robot.name, "arm");
  ASSERT_EQ(robot.links.size(), 3u);
  ASSERT_EQ(robot.joints.size(), 2u);
  const auto roots = robot.rootLinks();
  ASSERT_EQ(roots.size(), 1u);
  EXPECT_EQ(roots[0]->name, "base");

  const PhUrdfLink &base = robot.links[0];
  ASSERT_TRUE(base.inertial);
  EXPECT_FLOAT_EQ(base.inertial->mass, 2.5f);
  EXPECT_FLOAT_EQ(base.inertial->ixy, 0.1f);
  EXPECT_FLOAT_EQ(base.inertial->origin.xyz.z(), 0.1f);
  ASSERT_EQ(base.visuals.size(), 2u);
  EXPECT_EQ(base.visuals[0].geometry.type, PhUrdfGeometry::Type::Box);
  EXPECT_TRUE(base.visuals[0].geometry.size.isApprox(PhVector3f(1, 2, 3)));
  EXPECT_EQ(base.visuals[0].material, "blue");
  EXPECT_EQ(base.visuals[1].material, "red")
      << "a material defined inline is named as written";
  ASSERT_TRUE(robot.materials.contains("red"));
  EXPECT_FLOAT_EQ(robot.materials.at("red").color->a, 0.5f);
  ASSERT_EQ(base.collisions.size(), 1u);
  EXPECT_FLOAT_EQ(base.collisions[0].geometry.radius, 0.25f);

  const PhUrdfJoint &shoulder = robot.joints[0];
  EXPECT_EQ(shoulder.type, PhUrdfJoint::Type::Revolute);
  EXPECT_TRUE(shoulder.axis.isApprox(PhVector3f(0, 0, 1)))
      << "the axis comes out unit length";
  EXPECT_TRUE(shoulder.hasLimit);
  EXPECT_FLOAT_EQ(shoulder.lower, -1.0f);
  EXPECT_FLOAT_EQ(shoulder.velocity, 2.0f);
  EXPECT_FLOAT_EQ(shoulder.damping, 0.3f);
  EXPECT_NEAR(shoulder.origin.rpy.z(), kHalfPi, 1e-6f);

  const PhUrdfJoint &grip = robot.joints[1];
  EXPECT_EQ(grip.type, PhUrdfJoint::Type::Prismatic);
  EXPECT_TRUE(grip.axis.isApprox(PhVector3f(1, 0, 0))) << "URDF's default";
  EXPECT_EQ(grip.mimic, "shoulder");
  EXPECT_FLOAT_EQ(grip.mimicMultiplier, 0.5f);
  EXPECT_FLOAT_EQ(grip.mimicOffset, 0.1f);
  EXPECT_EQ(robot.parentJoint("finger"), &grip);
}

TEST(Urdf, RefusesWhatIsNotARobot) {
  PhUrdfRobot robot;
  std::string error;
  EXPECT_FALSE(parseUrdf("<mujoco/>", robot, &error));
  EXPECT_FALSE(parseUrdf("not xml at all <", robot, &error));
  EXPECT_FALSE(parseUrdf(R"(<robot name="r"><link name="a"/>
      <joint name="j" type="fixed"><parent link="a"/><child link="b"/></joint>
      </robot>)",
                         robot, &error))
      << "a joint to a link that is not there";
  EXPECT_NE(error.find("'b'"), std::string::npos) << error;
  EXPECT_FALSE(
      parseUrdf(R"(<robot name="r" xmlns:xacro="http://ros.org/wiki/xacro">
      <xacro:property name="w" value="1"/><link name="a"/></robot>)",
                robot, &error))
      << "unexpanded xacro";
  EXPECT_NE(error.find("xacro"), std::string::npos) << error;
}

TEST(Urdf, KnowsAUrdfByItsRootElement) {
  TempTree tree;
  EXPECT_TRUE(looksLikeUrdf(
      tree.write("a.urdf", "<?xml version=\"1.0\"?>\n<!-- arm -->\n"
                           "<robot name=\"a\"><link name=\"l\"/></robot>")
          .string()));
  EXPECT_FALSE(looksLikeUrdf(
      tree.write("b.xml", "<!-- <robot> --><mujoco><robot/></mujoco>")
          .string()));
  EXPECT_FALSE(looksLikeUrdf(tree.write("c.xml", "<robotics/>").string()));
}

TEST(Urdf, FindsPackagesAroundTheUrdf) {
  TempTree tree;
  // A workspace: the description package and a sibling holding the meshes.
  tree.write("ws/src/arm_description/package.xml",
             packageXml("arm_description"));
  const fs::path urdf =
      tree.write("ws/src/arm_description/urdf/arm.urdf", "<robot/>");
  tree.write("ws/src/arm_meshes_pkg/package.xml", packageXml("arm_meshes"));
  const fs::path mesh = tree.write("ws/src/arm_meshes_pkg/meshes/base.stl", "");
  const fs::path own = tree.write("ws/src/arm_description/meshes/link.stl", "");
  // A folder named as the package, with no package.xml: copied out by hand.
  const fs::path loose = tree.write("ws/src/loose/meshes/x.stl", "");

  PhUrdfPaths paths(urdf.string());
  paths.setSearchPaths({(tree.root() / "ws" / "src").string()});
  EXPECT_EQ(
      fs::path(paths.resolve("package://arm_description/meshes/link.stl")),
      own);
  EXPECT_EQ(fs::path(paths.resolve("package://arm_meshes/meshes/base.stl")),
            mesh)
      << "found by its package.xml's name, not its folder's";
  EXPECT_EQ(fs::path(paths.resolve("package://loose/meshes/x.stl")), loose);
  EXPECT_EQ(fs::path(paths.resolve("../meshes/link.stl")), own);
  EXPECT_EQ(fs::path(paths.resolve("file://" + own.generic_string())), own);
  EXPECT_TRUE(paths.resolve("package://nowhere/meshes/x.stl").empty());
  EXPECT_TRUE(
      paths.resolve("package://arm_description/meshes/none.stl").empty());
}

// The scene's axes are TF's: a link's forward is +z, its left -x, its up +y,
// so a node built from a joint sits where PhRosTfComponent3d would put it.
TEST(Urdf, LinksSitWhereTfWouldPutThem) {
  TempTree tree;
  const fs::path urdf = tree.write("arm.urdf", R"(<robot name="arm">
  <link name="base"/>
  <link name="upper"/>
  <joint name="shoulder" type="revolute">
    <parent link="base"/><child link="upper"/>
    <origin xyz="2 1 0.5" rpy="0.3 -0.2 1.5707963"/>
    <axis xyz="0 0 1"/>
  </joint>
</robot>)");
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  EXPECT_EQ(root->name(), "arm");
  PhNode3d *base = findDescendant(root.get(), "base");
  PhNode3d *upper = findDescendant(root.get(), "upper");
  ASSERT_TRUE(base && upper);
  EXPECT_EQ(upper->parent(), base);

  PhMatrix4f pose = PhMatrix4f::Identity();
  pose.toEigen().block<3, 3>(0, 0) =
      PhQuaternionf::fromEuler(0.3f, -0.2f, kHalfPi)
          .toRotationMatrix()
          .toEigen();
  pose(0, 3) = 2.0f;
  pose(1, 3) = 1.0f;
  pose(2, 3) = 0.5f;
  const PhMatrix4f expected = PhRosTfComponent3d::rosToScene(pose);
  const PhVector3f position = upper->transform().position();
  EXPECT_TRUE(position.isApprox(PhVector3f(-1.0f, 0.5f, 2.0f), 1e-5f));
  EXPECT_TRUE(upper->transform().rotation().toRotationMatrix().isApprox(
      expected.block<3, 3>(0, 0), 1e-5f));
}

TEST(Urdf, IsReadAgainByAReload) {
  TempTree tree;
  const auto robot = [&](const char *links) {
    return tree.write("arm.urdf",
                      std::string("<robot name=\"arm\">") + links + "</robot>");
  };
  const char *kBase = R"(<link name="base"><visual><geometry>
    <box size="1 1 1"/></geometry></visual></link>)";
  const char *kHand = R"(<link name="hand"><visual><geometry>
    <sphere radius="1"/></geometry></visual></link>)";
  const fs::path urdf = robot(kBase);
  PhUrdfContainer3dResource visuals;
  ASSERT_TRUE(visuals.loadSource(urdf.string()));
  visuals.load();
  const std::string hand = PhUrdfContainer3dResource::visualMeshId("hand", 0);
  EXPECT_EQ(visuals.findMesh(hand), nullptr);
  robot((std::string(kBase) + kHand).c_str());
  visuals.reload();
  EXPECT_NE(visuals.findMesh(hand), nullptr);

  // One it cannot read leaves it as it is.
  robot("<link name=");
  visuals.reload();
  EXPECT_NE(visuals.findMesh(hand), nullptr);
}

TEST(Urdf, MeshesTurnIntoTheScenesAxesAndScale) {
  TempTree tree;
  tree.write("bot/package.xml", packageXml("bot"));
  tree.write("bot/meshes/axes.obj", kAxesObj);
  const fs::path urdf = tree.write("bot/urdf/bot.urdf", R"(<robot name="bot">
  <material name="green"><color rgba="0 1 0 1"/></material>
  <link name="base">
    <visual>
      <geometry><mesh filename="package://bot/meshes/axes.obj" scale="2 3 4"/></geometry>
      <material name="green"/>
    </visual>
    <visual>
      <origin xyz="0 0 1"/>
      <geometry><mesh filename="package://bot/meshes/axes.obj" scale="2 3 4"/></geometry>
    </visual>
    <visual name="block">
      <geometry><box size="1 2 3"/></geometry>
    </visual>
  </link>
</robot>)");

  auto visuals = std::make_shared<PhUrdfContainer3dResource>();
  ASSERT_TRUE(visuals->loadSource(urdf.string()));
  const auto mesh =
      visuals->findMesh(PhUrdfContainer3dResource::visualMeshId("base", 0));
  ASSERT_TRUE(mesh && mesh->mesh());
  const auto positions = positionsOf(*mesh->mesh());
  // Forward 2 m, left 3 m, up 4 m.
  EXPECT_TRUE(containsPoint(positions, {0, 0, 2}));
  EXPECT_TRUE(containsPoint(positions, {-3, 0, 0}));
  EXPECT_TRUE(containsPoint(positions, {0, 4, 0}));
  EXPECT_EQ(
      visuals->findMesh(PhUrdfContainer3dResource::visualMeshId("base", 1)),
      mesh)
      << "the same file at the same scale is one mesh";

  const auto material =
      std::dynamic_pointer_cast<PhPbrMaterial3dResource>(visuals->findMaterial(
          PhUrdfContainer3dResource::visualMaterialId("base", 0, 0)));
  ASSERT_TRUE(material);
  EXPECT_FLOAT_EQ(material->baseColor().g, 1.0f)
      << "an OBJ with no materials of its own is painted the URDF's";

  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string(), visuals.get()));
  ASSERT_TRUE(root);
  PhNode3d *base = findDescendant(root.get(), "base");
  ASSERT_TRUE(base);
  const auto children = base->children();
  ASSERT_EQ(children.size(), 3u);
  EXPECT_TRUE(children[1]->transform().position().isApprox(PhVector3f(0, 1, 0)))
      << "a visual's origin is in the link's frame: up is +y";
  auto *meshComponent = children[0]->getComponent<PhMeshComponent3d>();
  ASSERT_TRUE(meshComponent);
  EXPECT_EQ(meshComponent->mesh().get(), mesh.get())
      << "the subtree references the published mesh";
  auto *renderer = children[0]->getComponent<PhMeshRendererComponent3d>();
  ASSERT_TRUE(renderer);
  ASSERT_EQ(renderer->materials().size(), 1u);
  EXPECT_EQ(renderer->materials()[0], material);

  EXPECT_EQ(children[2]->name(), "block");
  auto *box = children[2]->getComponent<PhMeshComponent3d>();
  ASSERT_TRUE(box && box->mesh());
  const auto &bounds = box->mesh()->mesh()->localBounds();
  // 1 m deep (forward, z), 2 m wide (x), 3 m tall (y).
  EXPECT_NEAR(bounds.max.x() - bounds.min.x(), 2.0f, 1e-4f);
  EXPECT_NEAR(bounds.max.y() - bounds.min.y(), 3.0f, 1e-4f);
  EXPECT_NEAR(bounds.max.z() - bounds.min.z(), 1.0f, 1e-4f);
}

// An arm on a table: a fixed base, a shoulder, a tool welded to the upper arm
// and two fingers, one mimicking the other.
constexpr const char *kArmUrdf = R"(<robot name="arm">
  <link name="base">
    <inertial><mass value="5"/><inertia ixx="1" ixy="0" ixz="0" iyy="1" iyz="0" izz="1"/></inertial>
    <collision><geometry><box size="1 2 3"/></geometry></collision>
  </link>
  <link name="upper">
    <inertial>
      <origin xyz="0 0 0.5"/>
      <mass value="2"/>
      <inertia ixx="1" ixy="0" ixz="0" iyy="2" iyz="0" izz="3"/>
    </inertial>
    <collision>
      <origin xyz="0 0 0.5"/>
      <geometry><cylinder radius="0.1" length="1"/></geometry>
    </collision>
    <collision><geometry><mesh filename="axes.obj"/></geometry></collision>
  </link>
  <link name="tool">
    <inertial>
      <origin xyz="0 0 1"/>
      <mass value="2"/>
      <inertia ixx="0" ixy="0" ixz="0" iyy="0" iyz="0" izz="0"/>
    </inertial>
  </link>
  <link name="finger_l"/>
  <link name="finger_r"/>
  <joint name="shoulder" type="revolute">
    <parent link="base"/><child link="upper"/>
    <origin xyz="0 0 0.2"/>
    <axis xyz="0 1 0"/>
    <limit lower="-1.5" upper="1.5" effort="50" velocity="1"/>
    <dynamics damping="0.7" friction="0.2"/>
  </joint>
  <joint name="tool_mount" type="fixed">
    <parent link="upper"/><child link="tool"/>
    <origin xyz="0 0 1"/>
  </joint>
  <joint name="finger_l_joint" type="prismatic">
    <parent link="tool"/><child link="finger_l"/>
    <axis xyz="1 0 0"/>
    <limit lower="0" upper="0.05" effort="5" velocity="0.1"/>
  </joint>
  <joint name="finger_r_joint" type="prismatic">
    <parent link="tool"/><child link="finger_r"/>
    <axis xyz="1 0 0"/>
    <limit lower="-0.05" upper="0" effort="5" velocity="0.1"/>
    <mimic joint="finger_l_joint" multiplier="-1" offset="0"/>
  </joint>
</robot>)";

TEST(UrdfPhysics, LinksThatMoveGetBodiesAndJoints) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  PhNode3d *base = findDescendant(root.get(), "base");
  PhNode3d *upper = findDescendant(root.get(), "upper");
  PhNode3d *tool = findDescendant(root.get(), "tool");
  PhNode3d *fingerL = findDescendant(root.get(), "finger_l");
  PhNode3d *fingerR = findDescendant(root.get(), "finger_r");
  ASSERT_TRUE(base && upper && tool && fingerL && fingerR);

  auto *baseBody = base->getComponent<PhRigidBodyComponent3d>();
  auto *upperBody = upper->getComponent<PhRigidBodyComponent3d>();
  ASSERT_TRUE(baseBody && upperBody);
  EXPECT_EQ(baseBody->motionType(), PhPhysicsBodyMotion::Static)
      << "the base is pinned where it is dropped";
  EXPECT_EQ(upperBody->motionType(), PhPhysicsBodyMotion::Dynamic);
  EXPECT_EQ(tool->getComponent<PhRigidBodyComponent3d>(), nullptr)
      << "a welded link rides on its parent's body";
  EXPECT_EQ(tool->getComponent<PhJointComponent3d>(), nullptr);

  auto *shoulder = upper->getComponent<PhJointComponent3d>();
  ASSERT_TRUE(shoulder);
  EXPECT_EQ(shoulder->name(), "shoulder");
  EXPECT_EQ(shoulder->jointType(), PhPhysicsJointType::Hinge);
  EXPECT_EQ(shoulder->connectedBody().get(), baseBody);
  EXPECT_TRUE(shoulder->anchor().isApprox(PhVector3f::Zero()));
  // ROS's +y (left) is the scene's -x; the hinge's sense turns with the
  // mirror, so its axis comes out +x.
  EXPECT_TRUE(shoulder->axis().isApprox(PhVector3f(1, 0, 0)));
  EXPECT_FLOAT_EQ(shoulder->lowerLimit(), -1.5f);
  EXPECT_FLOAT_EQ(shoulder->upperLimit(), 1.5f);
  EXPECT_FLOAT_EQ(shoulder->damping(), 0.7f);
  EXPECT_FLOAT_EQ(shoulder->frictionLoss(), 0.2f);

  auto *left = fingerL->getComponent<PhJointComponent3d>();
  auto *right = fingerR->getComponent<PhJointComponent3d>();
  ASSERT_TRUE(left && right);
  EXPECT_EQ(left->jointType(), PhPhysicsJointType::Slider);
  EXPECT_TRUE(left->axis().isApprox(PhVector3f(0, 0, 1)))
      << "a slide along ROS's forward is along the scene's +z";
  EXPECT_EQ(left->connectedBody().get(), upperBody)
      << "a joint on a welded link holds to the body it rides on";

  auto *coupling = root->getComponent<PhJointCouplingComponent3d>();
  ASSERT_TRUE(coupling);
  EXPECT_EQ(coupling->jointA().get(), right) << "the follower";
  EXPECT_EQ(coupling->jointB().get(), left) << "the one it follows";
  EXPECT_FLOAT_EQ(coupling->polycoef()[0], 0.0f);
  EXPECT_FLOAT_EQ(coupling->polycoef()[1], -1.0f);

  EXPECT_TRUE(excluded(*baseBody, *upperBody))
      << "neighbours do not collide where they meet";
}

TEST(UrdfPhysics, LinksLeaveEachOtherAloneUnlessAskedNotTo) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  const auto bodies = [](PhNode3d *root) {
    return std::array{
        findDescendant(root, "base")->getComponent<PhRigidBodyComponent3d>(),
        findDescendant(root, "upper")->getComponent<PhRigidBodyComponent3d>(),
        findDescendant(root, "finger_l")
            ->getComponent<PhRigidBodyComponent3d>()};
  };

  std::unique_ptr<PhNode3d> loose(importUrdfScene(urdf.string()));
  ASSERT_TRUE(loose);
  const auto [base, upper, finger] = bodies(loose.get());
  EXPECT_TRUE(excluded(*base, *finger))
      << "a folded arm's hulls would hold each other still";

  PhUrdfPhysicsOptions options;
  options.selfCollision = true;
  std::unique_ptr<PhNode3d> solid(
      importUrdfScene(urdf.string(), nullptr, options));
  ASSERT_TRUE(solid);
  const auto [sBase, sUpper, sFinger] = bodies(solid.get());
  EXPECT_TRUE(excluded(*sBase, *sUpper)) << "neighbours still never meet";
  EXPECT_TRUE(excluded(*sUpper, *sFinger));
  EXPECT_FALSE(excluded(*sBase, *sFinger));
}

TEST(UrdfPhysics, AWeldedLinksMassJoinsItsBody) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto *body = findDescendant(root.get(), "upper")
                   ->getComponent<PhRigidBodyComponent3d>();
  ASSERT_TRUE(body);

  // 2 kg 0.5 m up and the tool's 2 kg 2 m up: 4 kg at 1.25 m, up being +y.
  EXPECT_FLOAT_EQ(body->mass(), 4.0f);
  EXPECT_TRUE(body->centerOfMass().isApprox(PhVector3f(0, 1.25f, 0), 1e-5f));

  // The tensor the body holds, back in the scene's axes, is the parts' moved
  // to the shared centre: each 0.75 m from it along y adds 2*0.75^2 about x
  // and z.
  const PhMatrix3f rotation = body->inertiaRotation().toRotationMatrix();
  const PhVector3f diagonal = body->inertiaDiagonal();
  Eigen::Matrix3f held = rotation.toEigen() * diagonal.toEigen().asDiagonal() *
                         rotation.toEigen().transpose();
  const float shift = 2.0f * 2.0f * 0.75f * 0.75f;
  // ROS (ixx, iyy, izz) = (1, 2, 3) is scene x <- iyy, y <- izz, z <- ixx.
  Eigen::Matrix3f expected = Eigen::Matrix3f::Zero();
  expected(0, 0) = 2.0f + shift;
  expected(1, 1) = 3.0f;
  expected(2, 2) = 1.0f + shift;
  EXPECT_TRUE(held.isApprox(expected, 1e-4f)) << held;
}

TEST(UrdfPhysics, CollidersSitOnTheirLinks) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);

  // The base's own, not its child link's of the same name.
  auto *baseCollision =
      findDescendant(root.get(), "base")->findChild("collision_0");
  ASSERT_TRUE(baseCollision);
  auto *box = baseCollision->getComponent<PhColliderComponent3d>();
  ASSERT_TRUE(box && box->shape());
  EXPECT_EQ(box->shape()->shapeType(), PhCollisionShapeType::Box);
  EXPECT_TRUE(
      box->shape()->halfExtents().isApprox(PhVector3f(1.0f, 1.5f, 0.5f)));

  PhNode3d *upper = findDescendant(root.get(), "upper");
  auto *cylinderNode = upper->findChild("collision_0");
  ASSERT_TRUE(cylinderNode);
  EXPECT_TRUE(
      cylinderNode->transform().position().isApprox(PhVector3f(0, 0.5f, 0)));
  auto *cylinder = cylinderNode->getComponent<PhColliderComponent3d>();
  ASSERT_TRUE(cylinder && cylinder->shape());
  EXPECT_EQ(cylinder->shape()->shapeType(), PhCollisionShapeType::Cylinder);
  EXPECT_FLOAT_EQ(cylinder->shape()->height(), 1.0f);

  auto *meshNode = upper->findChild("collision_1");
  ASSERT_TRUE(meshNode);
  auto *hull = meshNode->getComponent<PhColliderComponent3d>();
  ASSERT_TRUE(hull && hull->shape());
  EXPECT_EQ(hull->shape()->shapeType(), PhCollisionShapeType::ConvexHull)
      << "a moving body's mesh collides as its hull";
  EXPECT_TRUE(hull->shape()->mesh());
}

TEST(UrdfPhysics, AFreeBaseFalls) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  PhUrdfPhysicsOptions options;
  options.fixedBase = false;
  std::unique_ptr<PhNode3d> root(
      importUrdfScene(urdf.string(), nullptr, options));
  ASSERT_TRUE(root);
  auto *body = findDescendant(root.get(), "base")
                   ->getComponent<PhRigidBodyComponent3d>();
  ASSERT_TRUE(body);
  EXPECT_EQ(body->motionType(), PhPhysicsBodyMotion::Dynamic);
}

TEST(UrdfPhysics, EveryJointThatMovesGetsAServo) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  EXPECT_TRUE(root->getComponent<PhRobotComponent3d>());

  PhNode3d *upper = findDescendant(root.get(), "upper");
  auto *servo = upper->getComponent<PhActuatorComponent3d>();
  ASSERT_TRUE(servo);
  EXPECT_EQ(servo->name(), "shoulder");
  EXPECT_EQ(servo->targetJoint().get(),
            upper->getComponent<PhJointComponent3d>());
  EXPECT_EQ(servo->actuatorType(), PhPhysicsActuatorType::Position);
  EXPECT_FLOAT_EQ(servo->controlMin(), -1.5f);
  EXPECT_FLOAT_EQ(servo->controlMax(), 1.5f);
  EXPECT_FLOAT_EQ(servo->forceMax(), 50.0f) << "the URDF's effort";
  EXPECT_GT(upper->getComponent<PhJointComponent3d>()->armature(), 0.0f);

  EXPECT_TRUE(findDescendant(root.get(), "finger_l")
                  ->getComponent<PhActuatorComponent3d>());
  EXPECT_FALSE(findDescendant(root.get(), "finger_r")
                   ->getComponent<PhActuatorComponent3d>())
      << "a mimic joint is moved by its coupling";
}

TEST(UrdfDevice, OffersAnActuatorPerJointThatMoves) {
  TempTree tree;
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  PhUrdfDeviceResource device;
  EXPECT_TRUE(device.isSimulated());
  device.setRobot(urdf.string());
  device.setVelocityJoints("shoulder");

  const auto shoulder = device.findActuator("shoulder");
  ASSERT_TRUE(shoulder);
  EXPECT_EQ(shoulder->type(), PhActuatorType::Velocity);
  EXPECT_FLOAT_EQ(shoulder->range().max, 1.0f) << "the URDF's velocity limit";
  const auto finger = device.findActuator("finger_l_joint");
  ASSERT_TRUE(finger);
  EXPECT_EQ(finger->type(), PhActuatorType::Position);
  EXPECT_EQ(finger->motion(), PhActuatorMotion::Linear);
  EXPECT_FLOAT_EQ(finger->range().max, 0.05f);
  EXPECT_FALSE(device.findActuator("finger_r_joint"));
  EXPECT_FALSE(device.findActuator("tool_mount"));
}

// The robot answers to its device by joint name: a command becomes its servo's
// control, and where the joint got to goes back.
TEST(RobotComponent, DrivesTheServosAndReportsWhereTheJointsAre) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  auto *robot = root->getComponent<PhRobotComponent3d>();
  ASSERT_TRUE(robot);
  robot->setDevice(PhRef<PhSensorSourceResource>(device));

  PhNode3d *upper = findDescendant(root.get(), "upper");
  auto *servo = upper->getComponent<PhActuatorComponent3d>();
  const PhVector3f axis = upper->getComponent<PhJointComponent3d>()->axis();
  const PhQuaternionf zero = upper->transform().rotation();

  robot->startNode();
  device->findActuator("shoulder")->command(0.5f);
  robot->updateNode(0.1);
  EXPECT_FLOAT_EQ(servo->control(), 0.5f);

  // The simulation turned the joint 0.3 rad.
  upper->transform().setRotation(zero * PhQuaternionf(axis, 0.3f));
  robot->updateNode(0.1);
  ASSERT_TRUE(device->findActuator("shoulder")->hasFeedback());
  EXPECT_NEAR(device->findActuator("shoulder")->feedback(), 0.3f, 1e-4f);

  // Past pi a continuous joint keeps counting.
  upper->transform().setRotation(zero * PhQuaternionf(axis, 3.0f));
  robot->updateNode(0.1);
  upper->transform().setRotation(zero * PhQuaternionf(axis, 3.4f));
  robot->updateNode(0.1);
  EXPECT_NEAR(device->findActuator("shoulder")->feedback(), 3.4f, 1e-3f);
  robot->stopNode();

  // Told to hold a speed, the servo becomes a velocity servo with its damping
  // for a gain, and gets its own back afterwards.
  device->setVelocityJoints("shoulder");
  upper->transform().setRotation(zero);
  robot->startNode();
  device->findActuator("shoulder")->command(1.0f);
  robot->updateNode(0.1);
  EXPECT_EQ(servo->actuatorType(), PhPhysicsActuatorType::Velocity);
  EXPECT_FLOAT_EQ(servo->gain(), 2.0f);
  EXPECT_FLOAT_EQ(servo->control(), 1.0f);
  upper->transform().setRotation(zero * PhQuaternionf(axis, 0.2f));
  robot->updateNode(0.1);
  EXPECT_NEAR(device->findActuator("shoulder")->feedback(), 2.0f, 1e-3f)
      << "a wheel reports its speed";
  robot->stopNode();
  EXPECT_EQ(servo->actuatorType(), PhPhysicsActuatorType::Position);
  EXPECT_FLOAT_EQ(servo->gain(), 50.0f);
}

// The scene updates before the first physics step, when every joint still
// sits at its zero: until the simulation has moved a joint, it is where the
// simulation starts it, not 0 (a supervisor holding 0 would drive it there).
TEST(RobotComponent, AJointIsWhereItStartsUntilTheSimulationMovesIt) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  auto *robot = root->getComponent<PhRobotComponent3d>();
  robot->setDevice(PhRef<PhSensorSourceResource>(device));
  PhNode3d *upper = findDescendant(root.get(), "upper");
  auto *joint = upper->getComponent<PhJointComponent3d>();
  joint->setInitialPosition(0.4f);
  const PhVector3f axis = joint->axis();
  const PhQuaternionf zero = upper->transform().rotation();

  robot->startNode();
  robot->updateNode(0.1);
  const auto shoulder = device->findActuator("shoulder");
  ASSERT_TRUE(shoulder->hasFeedback());
  EXPECT_FLOAT_EQ(shoulder->feedback(), 0.4f) << "not yet stepped";

  upper->transform().setRotation(zero * PhQuaternionf(axis, 0.3f));
  robot->updateNode(0.1);
  EXPECT_NEAR(shoulder->feedback(), 0.3f, 1e-4f);
  upper->transform().setRotation(zero);
  robot->updateNode(0.1);
  EXPECT_NEAR(shoulder->feedback(), 0.0f, 1e-4f) << "moved back to its zero";
  robot->stopNode();
}

// Let go by its device (a supervisor damping the robot), the simulated servo
// pushes nothing, as a limp one; a command takes it again with its gains.
TEST(RobotComponent, AReleasedServoGoesLimpInTheSimulationToo) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  auto *robot = root->getComponent<PhRobotComponent3d>();
  robot->setDevice(PhRef<PhSensorSourceResource>(device));
  auto *servo = findDescendant(root.get(), "upper")
                    ->getComponent<PhActuatorComponent3d>();

  robot->startNode();
  device->findActuator("shoulder")->command(0.5f);
  robot->updateNode(0.1);
  EXPECT_FLOAT_EQ(servo->gain(), 50.0f);
  device->releaseActuator("shoulder");
  robot->updateNode(0.1);
  EXPECT_FLOAT_EQ(servo->gain(), 0.0f);
  device->findActuator("shoulder")->command(0.25f);
  robot->updateNode(0.1);
  EXPECT_FLOAT_EQ(servo->gain(), 50.0f);
  EXPECT_FLOAT_EQ(servo->control(), 0.25f);
  robot->stopNode();
}

// Watching a real robot: its servos' readings pose the model, whose bodies
// stop falling meanwhile.
TEST(RobotComponent, FollowsWhereTheDeviceMeasuredTheJoints) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  auto *robot = root->getComponent<PhRobotComponent3d>();
  robot->setDevice(PhRef<PhSensorSourceResource>(device));
  robot->setMode(PhRobotMode::Follow);

  PhNode3d *upper = findDescendant(root.get(), "upper");
  PhNode3d *finger = findDescendant(root.get(), "finger_l");
  auto *body = upper->getComponent<PhRigidBodyComponent3d>();
  const PhVector3f axis = upper->getComponent<PhJointComponent3d>()->axis();
  const PhQuaternionf zero = upper->transform().rotation();
  const PhVector3f fingerZero = finger->transform().position();

  robot->startNode();
  EXPECT_EQ(body->effectiveMotionType(), PhPhysicsBodyMotion::Kinematic);
  device->findActuator("shoulder")->setFeedback(0.7f);
  device->findActuator("finger_l_joint")->setFeedback(0.02f);
  robot->updateNode(0.1);
  EXPECT_TRUE(upper->transform().rotation().toRotationMatrix().isApprox(
      (zero * PhQuaternionf(axis, 0.7f)).toRotationMatrix(), 1e-5f));
  EXPECT_TRUE(finger->transform().position().isApprox(
      fingerZero + PhVector3f(0, 0, 0.02f), 1e-5f))
      << "the finger slides along ROS's x, the scene's +z";
  robot->stopNode();
  EXPECT_EQ(body->effectiveMotionType(), PhPhysicsBodyMotion::Dynamic);
}

// What the servos say while it runs is not the scene: saved then, a robot is
// what it was authored as, or its pose would become the next run's zero and
// the scene would stay unsaved for as long as a wheel jitters.
TEST(RobotComponent, FollowingLeavesNothingToSave) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  auto *robot = root->getComponent<PhRobotComponent3d>();
  robot->setDevice(PhRef<PhSensorSourceResource>(device));
  robot->setMode(PhRobotMode::Follow);
  const PhArchive before = PhScene3dArchive::saveNode(*root);

  robot->startNode();
  device->findActuator("shoulder")->setFeedback(0.7f);
  robot->updateNode(0.1);
  PhNode3d *upper = findDescendant(root.get(), "upper");
  const PhQuaternionf posed = upper->transform().rotation();
  EXPECT_TRUE(PhScene3dArchive::saveNode(*root) == before);
  EXPECT_TRUE(upper->transform().rotation().toRotationMatrix().isApprox(
      posed.toRotationMatrix()))
      << "saving does not move it";
  EXPECT_EQ(upper->getComponent<PhRigidBodyComponent3d>()->motionType(),
            PhPhysicsBodyMotion::Dynamic);
  robot->stopNode();
  EXPECT_EQ(upper->savedPose(), nullptr);
}

// Switched while the scene runs: from the zeros the scene started with.
TEST(RobotComponent, ChangesModeWhileRunning) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  auto *robot = root->getComponent<PhRobotComponent3d>();
  robot->setDevice(PhRef<PhSensorSourceResource>(device));

  PhNode3d *upper = findDescendant(root.get(), "upper");
  auto *body = upper->getComponent<PhRigidBodyComponent3d>();
  const PhVector3f axis = upper->getComponent<PhJointComponent3d>()->axis();
  const PhQuaternionf zero = upper->transform().rotation();

  robot->startNode();
  EXPECT_EQ(body->motionType(), PhPhysicsBodyMotion::Dynamic);
  robot->setMode(PhRobotMode::Follow);
  EXPECT_EQ(body->effectiveMotionType(), PhPhysicsBodyMotion::Kinematic);
  device->findActuator("shoulder")->setFeedback(0.7f);
  robot->updateNode(0.1);

  // Back to driving: falling again, and measuring from the same zero.
  robot->setMode(PhRobotMode::Drive);
  EXPECT_EQ(body->effectiveMotionType(), PhPhysicsBodyMotion::Dynamic);
  EXPECT_TRUE(upper->transform().rotation().toRotationMatrix().isApprox(
      zero.toRotationMatrix(), 1e-5f));
  upper->transform().setRotation(zero * PhQuaternionf(axis, 0.3f));
  robot->updateNode(0.1);
  EXPECT_NEAR(device->findActuator("shoulder")->feedback(), 0.3f, 1e-4f);
  robot->stopNode();
}

// A real wheel reports a coarse speed and where it is: followed by how far it
// moved, from wherever its device counts, and not by integrating the speed.
TEST(RobotComponent, FollowsAWheelByWhereItIsNotHowFast) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  auto device = std::make_shared<PhUrdfDeviceResource>();
  device->setRobot(urdf.string());
  device->setVelocityJoints("shoulder");
  auto *robot = root->getComponent<PhRobotComponent3d>();
  robot->setDevice(PhRef<PhSensorSourceResource>(device));
  robot->setMode(PhRobotMode::Follow);

  PhNode3d *upper = findDescendant(root.get(), "upper");
  const PhVector3f axis = upper->getComponent<PhJointComponent3d>()->axis();
  const PhQuaternionf zero = upper->transform().rotation();
  const auto wheel = device->findActuator("shoulder");
  const auto turnedBy = [&](float angle) {
    return upper->transform().rotation().toRotationMatrix().isApprox(
        (zero * PhQuaternionf(axis, angle)).toRotationMatrix(), 1e-4f);
  };

  robot->startNode();
  wheel->setFeedback(9.0f); // a speed that, integrated, would be far off
  wheel->setPosition(40.0f);
  robot->updateNode(0.1);
  EXPECT_TRUE(turnedBy(0.0f)) << "the device's count is not the joint's zero";
  wheel->setPosition(40.5f);
  robot->updateNode(0.1);
  EXPECT_TRUE(turnedBy(0.5f));

  // The device started over: its new count is a new reference, not a jump.
  wheel->reset();
  robot->updateNode(0.1);
  wheel->setFeedback(0.0f);
  wheel->setPosition(0.0f);
  robot->updateNode(0.1);
  wheel->setPosition(0.25f);
  robot->updateNode(0.1);
  EXPECT_TRUE(turnedBy(0.75f));
  robot->stopNode();
}

TEST(UrdfImportCommand, BringsAWorldTheSceneLacksAndTakesItBack) {
  TempTree tree;
  tree.write("axes.obj", kAxesObj);
  const fs::path urdf = tree.write("arm.urdf", kArmUrdf);
  PhScene3d scene;
  PhNode3d *root = scene.rootNode();
  ASSERT_TRUE(root);
  const size_t before = root->childCount();

  PhUrdfImportCommand command(root, urdf.string());
  command.execute();
  ASSERT_TRUE(command.importedNode());
  EXPECT_EQ(command.importedNode()->name(), "arm");
  EXPECT_EQ(scene.physicsWorlds().size(), 1u)
      << "a robot dropped into a scene without a world would not simulate";

  command.undo();
  EXPECT_EQ(root->childCount(), before);
  EXPECT_TRUE(scene.physicsWorlds().empty());

  command.execute(); // redo
  EXPECT_EQ(scene.physicsWorlds().size(), 1u);
  EXPECT_EQ(root->childCount(), before + 2);

  // A scene that has a world keeps just that one.
  PhUrdfImportCommand second(root, urdf.string());
  second.execute();
  EXPECT_EQ(scene.physicsWorlds().size(), 1u);
}

TEST(Urdf, AMissingMeshLeavesTheRestOfTheRobot) {
  TempTree tree;
  const fs::path urdf = tree.write("bot.urdf", R"(<robot name="bot">
  <link name="base">
    <visual><geometry><mesh filename="package://gone/meshes/x.stl"/></geometry></visual>
    <visual><geometry><sphere radius="0.5"/></geometry></visual>
  </link>
</robot>)");
  std::unique_ptr<PhNode3d> root(importUrdfScene(urdf.string()));
  ASSERT_TRUE(root);
  PhNode3d *base = findDescendant(root.get(), "base");
  ASSERT_TRUE(base);
  ASSERT_EQ(base->children().size(), 1u);
  EXPECT_EQ(base->children()[0]->name(), "visual_1");
}
