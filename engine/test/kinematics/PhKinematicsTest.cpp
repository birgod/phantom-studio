#include "PhEngine.hpp"
#include "command/PhReflectedCommand.hpp"
#include "command/kinematics/PhCreateIkTargetCommand.hpp"
#include "core/PhTensor.hpp"
#include "kinematics/PhKinematicModel.hpp"
#include "kinematics/PhKinematicsProvider.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhInverseKinematicsComponent3d.hpp"
#include "scene/3d/components/PhLookAtComponent3d.hpp"
#include "scene/3d/components/PhTwoBoneIkComponent3d.hpp"
#include "scene/3d/components/physics/PhJointComponent3d.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/kinematics/PhForwardKinematicsNode.hpp"
#include "scene/graph/nodes/kinematics/PhInverseKinematicsNode.hpp"
#include "PhTestProviders.hpp"

#include <cmath>
#include <numbers>
#include <random>
#include <thread>

#include <gtest/gtest.h>

namespace {

constexpr double kPi = std::numbers::pi;

PhKinematicJoint link(std::string name, int parent, PhVector3d at,
                      PhKinematicJointType type = PhKinematicJointType::Fixed,
                      PhVector3d axis = PhVector3d::UnitZ()) {
  PhKinematicJoint joint;
  joint.name = name;
  joint.link = std::move(name);
  joint.parent = parent;
  joint.origin.position = at;
  joint.type = type;
  joint.axis = axis;
  return joint;
}

// Two links in the XY plane, 0.3 and 0.25 long, turning about Z.
PhKinematicModel planarArm() {
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(
      link("shoulder", 0, PhVector3d::Zero(), PhKinematicJointType::Revolute));
  model.joints.push_back(link("elbow", 1, PhVector3d(0.3, 0.0, 0.0),
                              PhKinematicJointType::Revolute));
  model.joints.push_back(link("tip", 2, PhVector3d(0.25, 0.0, 0.0)));
  return model;
}

PhVector3d planarTip(double a, double b) {
  return PhVector3d(0.3 * std::cos(a) + 0.25 * std::cos(a + b),
                    0.3 * std::sin(a) + 0.25 * std::sin(a + b), 0.0);
}

// Six turning joints and a wrist, as an industrial arm has them.
PhKinematicModel sixAxisArm() {
  using T = PhKinematicJointType;
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(
      link("j1", 0, PhVector3d::Zero(), T::Revolute, PhVector3d::UnitY()));
  model.joints.push_back(link("j2", 1, PhVector3d(0.0, 0.1, 0.0), T::Revolute));
  model.joints.push_back(link("j3", 2, PhVector3d(0.3, 0.0, 0.0), T::Revolute));
  model.joints.push_back(link("j4", 3, PhVector3d(0.25, 0.0, 0.0), T::Revolute,
                              PhVector3d::UnitX()));
  model.joints.push_back(
      link("j5", 4, PhVector3d(0.05, 0.0, 0.0), T::Revolute));
  model.joints.push_back(link("j6", 5, PhVector3d(0.05, 0.0, 0.0), T::Revolute,
                              PhVector3d::UnitX()));
  model.joints.push_back(link("tool", 6, PhVector3d(0.05, 0.0, 0.0)));
  return model;
}

std::unique_ptr<PhKinematicsSolver> solverFor(const PhKinematicModel &model) {
  return phCreateDlsKinematicsProvider()->createSolver(model);
}

double distance(const PhVector3d &a, const PhVector3d &b) {
  return (a - b).norm();
}

// q and -q are the same rotation: 2 pi apart as angle() reads them.
double angleBetween(const PhQuaterniond &a, const PhQuaterniond &b) {
  const double angle = (a.inverse() * b).normalized().angle();
  return std::min(angle, 2 * kPi - angle);
}

// The engine's own solver as the engine registers it: the default.
void ensureServer() {
  auto &providers = PhTestProviders::server();
  if (providers.find<PhKinematicsProvider>("dls"))
    return;
  providers.add(phCreateDlsKinematicsProvider());
  providers.setDefault(std::string(PhKinematicsProvider::kKind), "dls");
}

} // namespace

TEST(PhKinematicModel, ForwardFollowsTheJoints) {
  const PhKinematicModel model = planarArm();
  ASSERT_EQ(model.coordinateCount(), 2);
  for (const auto [a, b] : {std::pair{0.0, 0.0}, {0.4, -1.1}, {-2.0, 2.5}}) {
    const auto frames = model.forward({a, b});
    EXPECT_LT(distance(frames[3].position, planarTip(a, b)), 1e-12);
    EXPECT_NEAR(frames[3].rotation.angle(),
                std::abs(std::remainder(a + b, 2 * kPi)), 1e-9);
  }
}

TEST(PhKinematicModel, AJointReadsBackTheCoordinateThatMovedIt) {
  PhKinematicJoint joint;
  joint.type = PhKinematicJointType::Revolute;
  joint.axis = PhVector3d(0.0, 1.0, 1.0).normalized();
  joint.anchor = PhVector3d(0.1, -0.2, 0.3);
  for (const double angle : {0.0, 0.7, -2.9, 3.1})
    EXPECT_NEAR(joint.coordinateOf(joint.motion(angle)), angle, 1e-12);
  // About the anchor, which stays put.
  const PhKinematicPose turned = joint.motion(1.0);
  EXPECT_LT(distance(turned.position + turned.rotation.rotate(joint.anchor),
                     joint.anchor),
            1e-12);
  // Past pi, the turn nearest the one it came from.
  EXPECT_NEAR(joint.coordinateOf(joint.motion(3.5), 3.0), 3.5, 1e-12);
  EXPECT_NEAR(joint.coordinateOf(joint.motion(3.5)), 3.5 - 2 * kPi, 1e-12);

  joint.type = PhKinematicJointType::Prismatic;
  EXPECT_NEAR(joint.coordinateOf(joint.motion(-0.04)), -0.04, 1e-12);
}

TEST(PhKinematicsSolver, ReachesAPlaceWithinReach) {
  const PhKinematicModel model = planarArm();
  auto solver = solverFor(model);
  PhIkRequest request;
  request.targets.push_back({3, planarTip(0.8, -1.3)});
  const PhIkResult result = solver->solve(request);
  ASSERT_TRUE(result.reached);
  EXPECT_LT(distance(model.forward(result.coordinates)[3].position,
                     planarTip(0.8, -1.3)),
            1e-4);
  EXPECT_LE(result.positionError, 1e-4);
}

TEST(PhKinematicsSolver, KeepsToTheElbowItStartedFrom) {
  // Two answers reach this place: the elbow bent either way. Starting near
  // one, the arm must stay on it rather than swing over to the other.
  const PhKinematicModel model = planarArm();
  auto solver = solverFor(model);
  for (const double bend : {-1.2, 1.2}) {
    PhIkRequest request;
    request.targets.push_back(
        {3, planarTip(0.3, bend) + PhVector3d(0.01, 0.01, 0.0)});
    request.seed = {0.3, bend};
    const PhIkResult result = solver->solve(request);
    ASSERT_TRUE(result.reached);
    EXPECT_GT(result.coordinates[1] * bend, 0.0) << "bend " << bend;
    EXPECT_NEAR(result.coordinates[1], bend, 0.2);
  }
}

TEST(PhKinematicsSolver, StaysWithinLimitsAndSaysWhenItFallsShort) {
  PhKinematicModel model = planarArm();
  model.joints[2].lower = -0.5; // the elbow bends no further than this
  model.joints[2].upper = 0.5;
  auto solver = solverFor(model);
  PhIkRequest request;
  request.targets.push_back({3, planarTip(0.0, -1.5)});
  const PhIkResult result = solver->solve(request);
  EXPECT_FALSE(result.reached);
  EXPECT_GE(result.coordinates[1], -0.5 - 1e-12);
  EXPECT_LE(result.coordinates[1], 0.5 + 1e-12);
  // As near as it can: the elbow bent to its limit (either way reaches as
  // near), the arm turned towards the target.
  EXPECT_NEAR(std::abs(result.coordinates[1]), 0.5, 1e-3);
  const double nearest =
      std::sqrt(0.3 * 0.3 + 0.25 * 0.25 + 2 * 0.3 * 0.25 * std::cos(0.5)) -
      planarTip(0.0, -1.5).norm();
  const double left = distance(model.forward(result.coordinates)[3].position,
                               planarTip(0.0, -1.5));
  EXPECT_NEAR(result.positionError, left, 1e-9);
  EXPECT_NEAR(left, nearest, 1e-4);
}

TEST(PhKinematicsSolver, StretchesTowardsAPlaceOutOfReach) {
  const PhKinematicModel model = planarArm();
  auto solver = solverFor(model);
  PhIkRequest request;
  request.targets.push_back({3, PhVector3d(0.0, 1.0, 0.0)});
  request.seed = {0.5, 0.5};
  const PhIkResult result = solver->solve(request);
  EXPECT_FALSE(result.reached);
  EXPECT_NEAR(result.positionError, 1.0 - 0.55, 1e-3);
  EXPECT_LT(distance(model.forward(result.coordinates)[3].position,
                     PhVector3d(0.0, 0.55, 0.0)),
            1e-3);
}

TEST(PhKinematicsSolver, PlacesASixAxisToolAndTurnsIt) {
  const PhKinematicModel model = sixAxisArm();
  auto solver = solverFor(model);
  std::mt19937 random(7);
  std::uniform_real_distribution<double> range(-1.2, 1.2);
  for (int trial = 0; trial < 20; ++trial) {
    std::vector<double> pose(6);
    for (double &q : pose)
      q = range(random);
    const PhKinematicPose goal = model.forward(pose)[7];
    PhIkRequest request;
    request.targets.push_back({7, goal.position, goal.rotation, 1.0, 1.0});
    const PhIkResult result = solver->solve(request);
    ASSERT_TRUE(result.reached) << "trial " << trial;
    const PhKinematicPose got = model.forward(result.coordinates)[7];
    EXPECT_LT(distance(got.position, goal.position), 1e-4) << "trial " << trial;
    EXPECT_LT(angleBetween(got.rotation, goal.rotation), 1e-3)
        << "trial " << trial;
  }
}

TEST(PhKinematicsSolver, SlidesAPrismaticJoint) {
  using T = PhKinematicJointType;
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(
      link("lift", 0, PhVector3d::Zero(), T::Prismatic, PhVector3d::UnitY()));
  model.joints.push_back(link("reach", 1, PhVector3d::Zero(), T::Prismatic));
  model.joints[2].axis = PhVector3d::UnitX();
  model.joints[2].lower = 0.0;
  model.joints[2].upper = 0.4;
  auto solver = solverFor(model);
  PhIkRequest request;
  request.targets.push_back({2, PhVector3d(0.25, -0.1, 0.0)});
  const PhIkResult result = solver->solve(request);
  ASSERT_TRUE(result.reached);
  EXPECT_NEAR(result.coordinates[0], -0.1, 1e-4);
  EXPECT_NEAR(result.coordinates[1], 0.25, 1e-4);
}

// Two slides along the same line, one costing four times the other: the
// motion is shared as 1 / weight squared -- sixteen to one.
TEST(PhKinematicsSolver, AJointThatCostsMoreMovesLess) {
  using T = PhKinematicJointType;
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(
      link("cheap", 0, PhVector3d::Zero(), T::Prismatic, PhVector3d::UnitX()));
  model.joints.push_back(
      link("dear", 1, PhVector3d::Zero(), T::Prismatic, PhVector3d::UnitX()));
  model.joints[2].weight = 4.0;
  PhIkRequest request;
  request.targets.push_back({2, PhVector3d(0.34, 0.0, 0.0)});
  const PhIkResult result = solverFor(model)->solve(request);
  ASSERT_TRUE(result.reached);
  EXPECT_NEAR(result.coordinates[0], 0.32, 1e-3);
  EXPECT_NEAR(result.coordinates[1], 0.02, 1e-3);
}

TEST(PhKinematicsProviders, OffersItsOwnSolverAndThePluginsOnes) {
  ensureServer();
  PhTestProviders providers;
  const auto names = [] {
    return PhTestProviders::server().getNames(
        std::string(PhKinematicsProvider::kKind));
  };
  ASSERT_EQ(names(), std::vector<std::string>{"dls"});
  EXPECT_NE(phCreateKinematicsSolver(planarArm()), nullptr);
  EXPECT_EQ(phCreateKinematicsSolver(planarArm(), "nonesuch"), nullptr);

  struct Other : PhKinematicsProvider {
    std::string name() const override { return "other"; }
    std::unique_ptr<PhKinematicsSolver>
    createSolver(const PhKinematicModel &) override {
      return nullptr;
    }
  };
  providers.add(std::make_shared<Other>());
  EXPECT_EQ(names(), (std::vector<std::string>{"dls", "other"}));
  providers.remove<PhKinematicsProvider>("other");
  EXPECT_EQ(names(), std::vector<std::string>{"dls"});
}

namespace {

// The planar arm as a scene builds it: nodes, and hinges on them.
struct SceneArm {
  PhNode3d world{"World"};
  PhNode3d *root = world.createChild("Arm");
  PhNode3d *upper = nullptr;
  PhNode3d *fore = nullptr;
  PhNode3d *tip = nullptr;

  static void hinge(PhNode3d &node, const std::string &name) {
    auto joint = std::make_shared<PhJointComponent3d>();
    joint->setName(name);
    joint->setJointType(PhPhysicsJointType::Hinge);
    joint->setAxis(PhVector3f::UnitZ());
    node.addComponent(joint);
  }

  SceneArm() {
    root->transform().setPosition(PhVector3f(5.0f, 0.0f, 0.0f));
    upper = root->createChild("Upper");
    hinge(*upper, "shoulder");
    fore = upper->createChild("Fore");
    fore->transform().setPosition(PhVector3f(0.3f, 0.0f, 0.0f));
    hinge(*fore, "elbow");
    tip = fore->createChild("Tip");
    tip->transform().setPosition(PhVector3f(0.25f, 0.0f, 0.0f));
  }
};

PhVector3d worldOf(const PhNode3d &node) {
  const PhMatrix4f m = node.getWorldMatrix();
  return PhVector3d(m.toEigen()(0, 3), m.toEigen()(1, 3), m.toEigen()(2, 3));
}

} // namespace

TEST(PhKinematics3d, AModelOfANodeTreePosesItAsTheNodesWould) {
  SceneArm arm;
  const PhKinematicModel model = phKinematicModelOf(*arm.root);
  ASSERT_EQ(model.joints.size(), 4u);
  ASSERT_EQ(model.coordinateCount(), 2);
  EXPECT_EQ(model.findJoint("elbow"), 2);
  const int tip = model.findLink(arm.tip->getId());
  ASSERT_EQ(tip, 3);

  // Posed from the coordinates as a robot poses its nodes, the tip lands where
  // the model says, in the robot's frame.
  const std::vector<double> q{0.6, -0.9};
  const PhVector3f upperRest = arm.upper->transform().position();
  const PhQuaternionf upperRot = arm.upper->transform().rotation();
  const PhVector3f foreRest = arm.fore->transform().position();
  const PhQuaternionf foreRot = arm.fore->transform().rotation();
  phPoseJointNode(*arm.upper, upperRest, upperRot, model.joints[1], q[0]);
  phPoseJointNode(*arm.fore, foreRest, foreRot, model.joints[2], q[1]);
  const PhVector3d expected = planarTip(q[0], q[1]) + PhVector3d(5.0, 0.0, 0.0);
  EXPECT_LT(distance(worldOf(*arm.tip), expected), 1e-6);
  EXPECT_LT(distance(model.forward(q)[tip].position, planarTip(q[0], q[1])),
            1e-6);

  EXPECT_NEAR(
      phMeasureJointNode(*arm.fore, foreRest, foreRot, model.joints[2], 0.0),
      q[1], 1e-6);

  // While a robot poses them, its nodes' zeros are where they are saved.
  arm.fore->setSavedPose(PhTransformf(foreRest, foreRot));
  const PhKinematicModel again = phKinematicModelOf(*arm.root);
  EXPECT_LT(distance(again.joints[2].origin.position, PhVector3d(0.3, 0, 0)),
            1e-6);
}

TEST(PhInverseKinematicsNode, CommandsTheJointsThatReachTheTarget) {
  ensureServer();
  SceneArm arm;
  PhInverseKinematicsNode ik;
  ik.setRobot(arm.root->getId());
  ik.setTip(arm.tip->getId());
  ik.setJoints("elbow, shoulder");
  ik.sceneStart();

  const PhVector3d goal = planarTip(0.2, 1.1);
  ik.findInput("position")
      ->setValue(PhVariant(std::make_shared<PhVector3f>(
          static_cast<float>(goal.x()), static_cast<float>(goal.y()), 0.0f)));
  ik.process();
  EXPECT_EQ(ik.findOutput("error")->value().toString(), "");
  ASSERT_TRUE(ik.findOutput("reached")->value().toBool());
  const auto joints = ik.findOutput("joints")->value().getAs<PhTensor>();
  ASSERT_TRUE(joints);
  ASSERT_EQ(joints->elementCount(), 2);
  // In the order asked for: elbow first.
  const PhVector3d got =
      planarTip(joints->floatData()[1], joints->floatData()[0]);
  EXPECT_LT(distance(got, goal), 1e-3);

  // And back: where those coordinates put the tip.
  PhForwardKinematicsNode fk;
  fk.setRobot(arm.root->getId());
  fk.setTip(arm.tip->getId());
  fk.setJoints("elbow, shoulder");
  fk.sceneStart();
  fk.findInput("joints")->setValue(PhVariant(joints));
  fk.process();
  const auto at = fk.findOutput("position")->value().getAs<PhVector3f>();
  ASSERT_TRUE(at);
  EXPECT_NEAR(at->x(), goal.x(), 1e-3);
  EXPECT_NEAR(at->y(), goal.y(), 1e-3);
}

// A robot edited while the graph runs is solved as it is now: asked again
// every second.
TEST(PhForwardKinematicsNode, FollowsTheRobotAsItIsEdited) {
  ensureServer();
  SceneArm arm;
  PhForwardKinematicsNode fk;
  fk.setRobot(arm.root->getId());
  fk.setTip(arm.tip->getId());
  fk.setJoints("shoulder, elbow");
  fk.sceneStart();
  const float coordinates[] = {0.3f, 0.5f};
  fk.findInput("joints")->setValue(
      PhVariant(PhTensor::fromFloats({2}, coordinates)));
  fk.process();
  const auto before = fk.findOutput("position")->value().getAs<PhVector3f>();
  ASSERT_TRUE(before);
  const PhVector3f was = *before;

  // The tool made 10 cm longer, along the arm's last link.
  const PhVector3f offset = arm.tip->transform().position();
  arm.tip->transform().setPosition(PhVector3f(Eigen::Vector3f(
      offset.toEigen() + 0.1f * offset.toEigen().normalized())));
  fk.process();
  EXPECT_LT(
      (*fk.findOutput("position")->value().getAs<PhVector3f>() - was).norm(),
      1e-6f)
      << "not asked again yet";
  std::this_thread::sleep_for(std::chrono::milliseconds(1050));
  fk.process();
  EXPECT_NEAR(
      (*fk.findOutput("position")->value().getAs<PhVector3f>() - was).norm(),
      0.1f, 1e-4f);
}

TEST(PhInverseKinematicsNode, SaysWhatIsMissing) {
  ensureServer();
  PhInverseKinematicsNode ik;
  ik.sceneStart();
  ik.process();
  EXPECT_NE(ik.findOutput("error")->value().toString().find("robot"),
            std::string::npos);

  SceneArm arm;
  ik.setRobot(arm.root->getId());
  ik.process();
  EXPECT_NE(ik.findOutput("error")->value().toString().find("tip"),
            std::string::npos);

  ik.setRobot("no-such-object");
  ik.process();
  ik.process();
  EXPECT_NE(ik.findOutput("error")->value().toString().find("No robot"),
            std::string::npos);
}

namespace {

// The arm with an IK component on it and a target beside it, loaded as a scene
// loads them: what runs in the editor while nothing plays.
struct IkArm : SceneArm {
  PhNode3d *target = world.createChild("Target");
  PhInverseKinematicsComponent3d *ik = nullptr;

  IkArm() {
    auto component = std::make_shared<PhInverseKinematicsComponent3d>();
    ik = component.get();
    root->addComponent(component);
    ik->setTip(PhRef<PhNode3d>(tip));
    ik->setTarget(PhRef<PhNode3d>(target));
    world.sceneLoad();
  }
  ~IkArm() { world.sceneUnload(); }

  void aimAt(const PhVector3d &inArm) {
    target->transform().setPosition(PhVector3f(
        5.0f + static_cast<float>(inArm.x()), static_cast<float>(inArm.y()),
        static_cast<float>(inArm.z())));
    ik->sceneUpdateContent();
  }
};

} // namespace

TEST(PhInverseKinematicsComponent3d, PosesTheArmOntoTheTargetAndKeepsItsZero) {
  IkArm arm;
  const PhVector3d goal = planarTip(0.5, -0.8);
  arm.aimAt(goal);
  EXPECT_TRUE(arm.ik->isReached()) << arm.ik->getStatus().message;
  EXPECT_LT(distance(worldOf(*arm.tip), goal + PhVector3d(5.0, 0.0, 0.0)),
            2e-3);
  const auto coordinates = arm.ik->getCoordinates();
  ASSERT_EQ(coordinates.size(), 2u);
  EXPECT_TRUE(coordinates.contains("shoulder"));
  EXPECT_TRUE(coordinates.contains("elbow"));

  // What a save writes is the zero, not the pose shown.
  ASSERT_NE(arm.fore->savedPose(), nullptr);
  EXPECT_LT((arm.fore->savedPose()->position() - PhVector3f(0.3f, 0, 0)).norm(),
            1e-6f);
  EXPECT_LT(arm.fore->savedPose()->rotation().angle(), 1e-6f);

  // Following the target as it moves.
  const PhVector3d next = planarTip(0.9, -0.6);
  arm.aimAt(next);
  EXPECT_LT(distance(worldOf(*arm.tip), next + PhVector3d(5.0, 0.0, 0.0)),
            2e-3);
}

TEST(PhInverseKinematicsComponent3d, SwitchedOffPutsTheJointsBack) {
  IkArm arm;
  arm.aimAt(planarTip(0.5, -0.8));
  ASSERT_NE(arm.fore->savedPose(), nullptr);
  arm.ik->setEnabled(false);
  EXPECT_EQ(arm.fore->savedPose(), nullptr);
  EXPECT_EQ(arm.upper->savedPose(), nullptr);
  EXPECT_LT(distance(worldOf(*arm.tip), PhVector3d(5.55, 0.0, 0.0)), 1e-6);
}

TEST(PhInverseKinematicsComponent3d, SaysHowFarATargetOutOfReachIs) {
  IkArm arm;
  arm.aimAt(PhVector3d(0.0, 1.0, 0.0));
  EXPECT_FALSE(arm.ik->isReached());
  EXPECT_NE(arm.ik->getStatus().message.find("450"), std::string::npos)
      << arm.ik->getStatus().message;
}

TEST(PhCreateIkTargetCommand, PutsATargetOnTheTipAndTakesItBack) {
  IkArm arm;
  arm.ik->setTarget(PhRef<PhNode3d>());
  PhCreateIkTargetCommand command(arm.ik);
  command.execute();
  PhNode3d *made = command.createdNode();
  ASSERT_NE(made, nullptr);
  EXPECT_EQ(made->getParent(), &arm.world); // beside the robot, not in it
  EXPECT_EQ(arm.ik->getTarget().get(), made);
  EXPECT_LT(distance(worldOf(*made), worldOf(*arm.tip)), 1e-6);

  command.undo();
  EXPECT_EQ(arm.ik->getTarget().get(), nullptr);
  EXPECT_EQ(made->getParent(), nullptr);
  command.execute();
  EXPECT_EQ(arm.ik->getTarget().get(), made);
  EXPECT_EQ(made->getParent(), &arm.world);
}

TEST(PhCreateIkTargetCommand, IsMadeByNameAsTheCardMenuMakesIt) {
  IkArm arm;
  arm.ik->setTarget(PhRef<PhNode3d>());
  std::string why;
  auto command = phCreateCommand(
      "CreateIkTargetCommand",
      PhArchive::object({{"args", PhArchive::array({arm.ik->getId()})}}), &why);
  ASSERT_NE(command, nullptr) << why;
  command->execute();
  EXPECT_NE(arm.ik->getTarget().get(), nullptr);
  // A second one does not take the first one's name.
  auto again = phCreateCommand(
      "CreateIkTargetCommand",
      PhArchive::object({{"args", PhArchive::array({arm.ik->getId()})}}), &why);
  ASSERT_NE(again, nullptr) << why;
  again->execute();
  EXPECT_EQ(arm.ik->getTarget().get()->getName(), "Tip Target (1)");
  EXPECT_EQ(command->getName(), "Create IK Target");
  EXPECT_EQ(phCreateCommand("NoSuchCommand", PhArchive::object(), &why),
            nullptr);
}

// --- P3: ball joints, skeletons, two-bone IK, look at ----------------------

namespace {

PhKinematicModel ballArm() {
  using T = PhKinematicJointType;
  PhKinematicModel model;
  model.joints.push_back(link("base", -1, PhVector3d::Zero()));
  model.joints.push_back(link("shoulder", 0, PhVector3d::Zero(), T::Ball));
  model.joints.push_back(link("elbow", 1, PhVector3d(0.3, 0.0, 0.0), T::Ball));
  model.joints.push_back(link("hand", 2, PhVector3d(0.25, 0.0, 0.0)));
  return model;
}

// A skeleton's arm: nodes and nothing else, as an imported character has.
struct Skeleton {
  PhNode3d world{"World"};
  PhNode3d *root = world.createChild("Character");
  PhNode3d *upper = root->createChild("UpperArm");
  PhNode3d *fore = upper->createChild("ForeArm");
  PhNode3d *hand = fore->createChild("Hand");
  PhNode3d *target = world.createChild("Target");

  Skeleton() {
    root->transform().setPosition(PhVector3f(0.0f, 1.0f, 0.0f));
    fore->transform().setPosition(PhVector3f(0.3f, 0.0f, 0.0f));
    hand->transform().setPosition(PhVector3f(0.25f, 0.0f, 0.0f));
    // Bent a little at the elbow, so it has a way it bends.
    fore->transform().setRotation(PhQuaternionf(PhVector3f::UnitY(), 0.2f));
  }
  void aim(const PhVector3f &at) { target->transform().setPosition(at); }
};

PhVector3f worldPos(const PhNode3d &node) {
  const PhMatrix4f m = node.getWorldMatrix();
  return PhVector3f(m.toEigen()(0, 3), m.toEigen()(1, 3), m.toEigen()(2, 3));
}

// The same rotation, either sign, to float precision. (angle() is acos of w,
// which near the identity cannot tell 1e-5 from 7e-4.)
bool sameRotation(const PhQuaternionf &a, const PhQuaternionf &b) {
  return std::abs(a.toEigen().dot(b.toEigen())) > 1.0f - 1e-6f;
}

PhVector3f worldAxis(const PhNode3d &node, const PhVector3f &axis) {
  return PhTransformf(node.getWorldMatrix()).rotation().rotate(axis);
}

} // namespace

TEST(PhKinematicModel, ABallJointReadsBackItsTurn) {
  PhKinematicJoint joint;
  joint.type = PhKinematicJointType::Ball;
  joint.anchor = PhVector3d(0.0, 0.1, 0.0);
  const double turn[3] = {0.3, -0.7, 1.1};
  double back[3] = {};
  joint.coordinatesOf(joint.motion(turn), {}, back);
  for (int i = 0; i < 3; ++i)
    EXPECT_NEAR(back[i], turn[i], 1e-12);
  EXPECT_EQ(joint.dof(), 3);

  joint.upper = 0.5; // no further than half a radian
  double far[3] = {0.0, 2.0, 0.0};
  joint.clamp(far);
  EXPECT_NEAR(far[1], 0.5, 1e-12);
}

// With a twist, a ball swings and twists each within its own: the turn about
// its axis apart from the swing after it.
TEST(PhKinematicModel, ABallSwingsAndTwistsEachWithinItsOwn) {
  const PhVector3d axis = PhVector3d::UnitY();
  const auto swingTwist = [&](const PhVector3d &turn) {
    const Eigen::Quaterniond q(
        Eigen::AngleAxisd(turn.norm(), turn.toEigen().normalized()));
    const double twist = 2.0 * std::atan2(q.vec().dot(axis.toEigen()), q.w());
    const Eigen::Quaterniond swung =
        q *
        Eigen::Quaterniond(Eigen::AngleAxisd(twist, axis.toEigen())).inverse();
    return std::pair{2.0 * std::atan2(swung.vec().norm(), std::abs(swung.w())),
                     twist};
  };
  // A twist alone, held to its limit; a swing alone, to its cone.
  auto [swing, twist] =
      swingTwist(phLimitBallTurn(PhVector3d(0, 1.0, 0), 0.5, 0.3, axis));
  EXPECT_NEAR(twist, 0.3, 1e-9);
  EXPECT_NEAR(swing, 0.0, 1e-9);
  std::tie(swing, twist) =
      swingTwist(phLimitBallTurn(PhVector3d(0.9, 0, 0), 0.5, 0.3, axis));
  EXPECT_NEAR(swing, 0.5, 1e-9);
  EXPECT_NEAR(twist, 0.0, 1e-9);
  // Both, each held to its own; within both, left alone.
  const Eigen::Quaterniond both(
      Eigen::AngleAxisd(1.0, Eigen::Vector3d::UnitZ()) *
      Eigen::AngleAxisd(0.8, Eigen::Vector3d::UnitY()));
  const Eigen::AngleAxisd bothAxis(both);
  std::tie(swing, twist) = swingTwist(phLimitBallTurn(
      PhVector3d(Eigen::Vector3d(bothAxis.axis() * bothAxis.angle())), 0.6, 0.3,
      axis));
  EXPECT_NEAR(swing, 0.6, 1e-9);
  EXPECT_NEAR(twist, 0.3, 1e-9);
  const PhVector3d small(0.1, 0.2, -0.05);
  EXPECT_LT((phLimitBallTurn(small, 0.6, 0.3, axis) - small).norm(), 1e-12);
  // No twist given: the whole turn to the cone, as before.
  EXPECT_NEAR(phLimitBallTurn(PhVector3d(0, 2.0, 0), 0.5, 0.0, axis).norm(),
              0.5, 1e-12);
}

TEST(PhKinematicsSolver, BallJointsPlaceAndTurnTheHand) {
  const PhKinematicModel model = ballArm();
  ASSERT_EQ(model.coordinateCount(), 6);
  auto solver = solverFor(model);
  std::mt19937 random(11);
  std::uniform_real_distribution<double> range(-0.8, 0.8);
  for (int trial = 0; trial < 10; ++trial) {
    std::vector<double> pose(6);
    for (double &q : pose)
      q = range(random);
    const PhKinematicPose goal = model.forward(pose)[3];
    PhIkRequest request;
    request.targets.push_back({3, goal.position, goal.rotation, 1.0, 1.0});
    const PhIkResult result = solver->solve(request);
    ASSERT_TRUE(result.reached) << "trial " << trial;
    const PhKinematicPose got = model.forward(result.coordinates)[3];
    EXPECT_LT(distance(got.position, goal.position), 1e-4);
    EXPECT_LT(angleBetween(got.rotation, goal.rotation), 1e-3);
  }
}

TEST(PhInverseKinematicsComponent3d, TurnsASkeletonsBones) {
  Skeleton s;
  auto component = std::make_shared<PhInverseKinematicsComponent3d>();
  s.root->addComponent(component);
  component->setTip(PhRef<PhNode3d>(s.hand));
  component->setTarget(PhRef<PhNode3d>(s.target));
  component->setBones(2); // forearm and upper arm
  s.world.sceneLoad();
  const PhVector3f goal(0.2f, 1.3f, 0.25f);
  s.aim(goal);
  component->sceneUpdateContent();
  EXPECT_TRUE(component->isReached()) << component->getStatus().message;
  EXPECT_LT((worldPos(*s.hand) - goal).norm(), 2e-3f);
  // The pose saved is the one the author left.
  ASSERT_NE(s.upper->savedPose(), nullptr);
  EXPECT_LT(s.upper->savedPose()->rotation().angle(), 1e-6f);
  s.world.sceneUnload();
}

namespace {

struct TwoBone : Skeleton {
  PhTwoBoneIkComponent3d *ik = nullptr;
  TwoBone() {
    auto component = std::make_shared<PhTwoBoneIkComponent3d>();
    ik = component.get();
    root->addComponent(component);
    ik->setTip(PhRef<PhNode3d>(hand));
    ik->setTarget(PhRef<PhNode3d>(target));
    world.sceneLoad();
  }
  ~TwoBone() { world.sceneUnload(); }
};

} // namespace

TEST(PhTwoBoneIkComponent3d, PutsTheHandOnTheTarget) {
  TwoBone s;
  const PhVector3f goal(0.25f, 1.2f, 0.2f);
  s.aim(goal);
  s.ik->sceneUpdateContent();
  EXPECT_LT((worldPos(*s.hand) - goal).norm(), 1e-4f)
      << s.ik->getStatus().message;
  // The bones keep their lengths.
  EXPECT_NEAR((worldPos(*s.fore) - worldPos(*s.upper)).norm(), 0.3f, 1e-5f);
  EXPECT_NEAR((worldPos(*s.hand) - worldPos(*s.fore)).norm(), 0.25f, 1e-5f);
}

TEST(PhTwoBoneIkComponent3d, TheElbowPointsAtThePole) {
  TwoBone s;
  auto *pole = s.world.createChild("Pole");
  s.ik->setPole(PhRef<PhNode3d>(pole));
  s.aim(PhVector3f(0.4f, 1.0f, 0.0f)); // straight out along X, within reach
  for (const float side : {1.0f, -1.0f}) {
    pole->transform().setPosition(PhVector3f(0.2f, 1.0f, side));
    s.ik->sceneUpdateContent();
    EXPECT_LT((worldPos(*s.hand) - PhVector3f(0.4f, 1.0f, 0.0f)).norm(), 1e-4f);
    EXPECT_GT(worldPos(*s.fore).z() * side, 0.05f) << "pole on " << side;
    EXPECT_NEAR(worldPos(*s.fore).y(), 1.0f, 1e-4f)
        << "bent in the pole's plane";
  }
}

TEST(PhTwoBoneIkComponent3d, PointsStraightAtATargetOutOfReach) {
  TwoBone s;
  s.aim(PhVector3f(0.0f, 3.0f, 0.0f));
  s.ik->sceneUpdateContent();
  const PhVector3f shoulder = worldPos(*s.upper);
  const PhVector3f toHand = worldPos(*s.hand) - shoulder;
  EXPECT_NEAR(toHand.norm(), 0.55f, 1e-3f);
  EXPECT_GT(toHand.normalized().dot(PhVector3f::UnitY()), 0.999f);
}

// Let to stretch, the limb grows as far as needed -- both bones alike -- or as
// far as allowed; what is saved is as long as the author made it.
TEST(PhTwoBoneIkComponent3d, StretchesToATargetOutOfReach) {
  TwoBone s;
  const PhVector3f lowerAt = s.fore->transform().position();
  const PhVector3f shoulder = worldPos(*s.upper);
  const PhVector3f goal = shoulder + PhVector3f(0, 0.55f * 1.3f, 0);
  s.aim(goal);
  s.ik->setMaxStretch(1.5);
  s.ik->sceneUpdateContent();
  EXPECT_LT((worldPos(*s.hand) - goal).norm(), 1e-3f)
      << s.ik->getStatus().message;
  EXPECT_NEAR((worldPos(*s.fore) - worldPos(*s.upper)).norm(), 0.3f * 1.3f,
              1e-3f);
  EXPECT_NEAR((worldPos(*s.hand) - worldPos(*s.fore)).norm(), 0.25f * 1.3f,
              1e-3f);
  ASSERT_NE(s.fore->savedPose(), nullptr);
  EXPECT_LT((s.fore->savedPose()->position() - lowerAt).norm(), 1e-6f);

  // Allowed less, as far as it may and no further.
  s.ik->setMaxStretch(1.1);
  s.ik->sceneUpdateContent();
  EXPECT_NEAR((worldPos(*s.hand) - shoulder).norm(), 0.55f * 1.1f, 2e-3f);
  // Within reach it keeps its length; off, it is as long as it was.
  s.aim(shoulder + PhVector3f(0.2f, 0.2f, 0.1f));
  s.ik->sceneUpdateContent();
  EXPECT_NEAR((worldPos(*s.fore) - worldPos(*s.upper)).norm(), 0.3f, 1e-5f);
  s.aim(goal);
  s.ik->sceneUpdateContent();
  s.ik->setEnabled(false);
  EXPECT_LT((s.fore->transform().position() - lowerAt).norm(), 1e-6f);
}

// A target nearer the shoulder than the limb folds (its upper arm longer
// than its forearm by more than that): let to, both bones shrink alike.
TEST(PhTwoBoneIkComponent3d, SquashesToATargetNearerThanItFolds) {
  TwoBone s;
  const PhVector3f shoulder = worldPos(*s.upper);
  const PhVector3f goal = shoulder + PhVector3f(0, 0.03f, 0); // fold: 0.05
  s.aim(goal);
  s.ik->sceneUpdateContent();
  EXPECT_GT((worldPos(*s.hand) - goal).norm(), 0.01f) << "folded, not there";
  s.ik->setMaxStretch(2.0);
  s.ik->sceneUpdateContent();
  EXPECT_LT((worldPos(*s.hand) - goal).norm(), 1e-3f)
      << s.ik->getStatus().message;
  EXPECT_NEAR((worldPos(*s.fore) - worldPos(*s.upper)).norm(), 0.3f * 0.6f,
              1e-3f);
  EXPECT_NEAR((worldPos(*s.hand) - worldPos(*s.fore)).norm(), 0.25f * 0.6f,
              1e-3f);
}

TEST(PhTwoBoneIkComponent3d, HalfWeightStaysHalfAndFollowsTheAnimationUnderIt) {
  TwoBone s;
  const PhQuaternionf authored = s.upper->transform().rotation();
  s.ik->setWeight(0.5);
  s.aim(PhVector3f(0.1f, 1.4f, 0.2f));
  s.ik->sceneUpdateContent();
  const PhVector3f once = worldPos(*s.hand);
  s.ik->sceneUpdateContent();
  // Again with nothing changed: the same, not halfway closer again.
  EXPECT_LT((worldPos(*s.hand) - once).norm(), 1e-6f);

  // An animation turns the upper arm: the pose under the IK is that now. What
  // is saved is the arm as it stood when the IK first took hold of it -- the
  // animation's pose is play, not the figure's.
  s.ik->setWeight(1.0);
  const PhQuaternionf animated(PhVector3f::UnitZ(), -0.6f);
  s.upper->transform().setRotation(animated);
  s.ik->sceneUpdateContent();
  EXPECT_LT((worldPos(*s.hand) - PhVector3f(0.1f, 1.4f, 0.2f)).norm(), 1e-4f);
  ASSERT_NE(s.upper->savedPose(), nullptr);
  EXPECT_TRUE(sameRotation(s.upper->savedPose()->rotation(), authored));

  // Switched off, the arm is the animation's again.
  s.ik->setEnabled(false);
  EXPECT_TRUE(sameRotation(s.upper->transform().rotation(), animated));
  EXPECT_EQ(s.upper->savedPose(), nullptr);
}

TEST(PhLookAtComponent3d, TurnsTheBonesAxisAtTheTarget) {
  PhNode3d world{"World"};
  auto *head = world.createChild("Head");
  auto *target = world.createChild("Target");
  head->transform().setPosition(PhVector3f(0.0f, 1.6f, 0.0f));
  target->transform().setPosition(PhVector3f(2.0f, 1.6f, 0.0f));
  auto look = std::make_shared<PhLookAtComponent3d>();
  head->addComponent(look);
  look->setTarget(PhRef<PhNode3d>(target));
  world.sceneLoad();

  look->sceneUpdateContent();
  EXPECT_GT(worldAxis(*head, PhVector3f::UnitZ()).dot(PhVector3f::UnitX()),
            0.9999f);

  look->setMaxAngle(45.0);
  look->sceneUpdateContent();
  EXPECT_NEAR(worldAxis(*head, PhVector3f::UnitZ()).dot(PhVector3f::UnitX()),
              std::sqrt(0.5f), 1e-4f);
  world.sceneUnload();
  EXPECT_LT(head->transform().rotation().angle(), 1e-6f) << "released";
}

TEST(PhCreatePoleTargetCommand, PutsThePoleWhereTheElbowAlreadyPoints) {
  TwoBone s;
  s.aim(worldPos(*s.hand)); // the target on the hand: nothing moves
  s.ik->sceneUpdateContent();
  const PhVector3f elbow = worldPos(*s.fore);

  PhCreatePoleTargetCommand pole(s.ik);
  pole.execute();
  ASSERT_NE(s.ik->getPole().get(), nullptr);
  // Under the shoulder's parent: outside the limb it solves.
  EXPECT_EQ(s.ik->getPole().get()->getParent(), s.root);
  s.ik->sceneUpdateContent();
  EXPECT_LT((worldPos(*s.fore) - elbow).norm(), 1e-4f)
      << "adding the pole moved the elbow";

  PhCreateIkTargetCommand target(s.ik);
  s.ik->setTarget(PhRef<PhNode3d>());
  target.execute();
  ASSERT_NE(s.ik->getTarget().get(), nullptr);
  EXPECT_LT((worldPos(*s.ik->getTarget().get()) - worldPos(*s.hand)).norm(),
            1e-5f);
  pole.undo();
  EXPECT_EQ(s.ik->getPole().get(), nullptr);
}
