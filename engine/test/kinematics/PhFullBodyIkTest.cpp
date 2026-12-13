#include "command/kinematics/PhCreateIkTargetCommand.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhFullBodyIkComponent3d.hpp"

#include <map>
#include <string>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;

Vec3 worldOf(const PhNode3d &node) {
  return node.getWorldMatrix().toEigen().topRightCorner<3, 1>();
}

// A figure standing on its floor facing -z, its left at +x, by Mixamo's
// names: arms hanging at its sides, knees a little forward.
struct Figure {
  PhNode3d *root = nullptr;
  std::map<std::string, PhNode3d *> bones;

  explicit Figure(PhNode3d &parent) {
    root = parent.createChild("Character");
    PhNode3d *hips = add(root, "Hips", {0, 0.95f, 0});
    PhNode3d *spine = add(hips, "Spine", {0, 0.12f, 0});
    PhNode3d *chest = add(spine, "Spine1", {0, 0.12f, 0});
    PhNode3d *upper = add(chest, "Spine2", {0, 0.12f, 0});
    PhNode3d *neck = add(upper, "Neck", {0, 0.15f, 0});
    add(neck, "Head", {0, 0.1f, 0});
    for (const char *side : {"Left", "Right"}) {
      const float x = std::string(side) == "Left" ? 1.0f : -1.0f;
      const std::string s(side);
      PhNode3d *shoulder = add(upper, s + "Shoulder", {0.05f * x, 0.1f, 0});
      PhNode3d *arm = add(shoulder, s + "Arm", {0.12f * x, 0, 0});
      PhNode3d *fore = add(arm, s + "ForeArm", {0, -0.28f, 0});
      add(fore, s + "Hand", {0, -0.25f, 0});
      PhNode3d *up = add(hips, s + "UpLeg", {0.1f * x, -0.05f, 0});
      PhNode3d *leg = add(up, s + "Leg", {0, -0.42f, -0.02f});
      PhNode3d *foot = add(leg, s + "Foot", {0, -0.4f, 0.02f});
      add(foot, s + "ToeBase", {0, -0.08f, -0.12f});
    }
  }

  PhNode3d *add(PhNode3d *parent, const std::string &name, const Vec3 &at) {
    PhNode3d *node = parent->createChild(name);
    node->transform().setPosition(PhVector3f(at));
    bones[name] = node;
    return node;
  }
  Vec3 at(const std::string &name) const { return worldOf(*bones.at(name)); }
  float length(const std::string &from, const std::string &to) const {
    return (at(to) - at(from)).norm();
  }
};

struct Stage {
  PhScene3d scene;
  PhNode3d *world = scene.getRootNode();
  Figure figure{*world};
  PhFullBodyIkComponent3d *ik = nullptr;

  Stage() {
    auto component = std::make_shared<PhFullBodyIkComponent3d>();
    ik = component.get();
    figure.root->addComponent(component);
    world->sceneLoad();
  }
  ~Stage() { world->sceneUnload(); }

  PhNode3d *target(const Vec3 &at) {
    PhNode3d *node = world->createChild("Target");
    node->transform().setPosition(PhVector3f(at));
    return node;
  }
  void step(int times = 1) {
    for (int i = 0; i < times; ++i) {
      ik->peelPose();
      ik->sceneUpdateContent();
    }
  }
};

} // namespace

// A hand put a little up and in front: the arm reaches, the feet stay, the
// bones keep their lengths, the elbow bends as an elbow does.
TEST(PhFullBodyIkComponent3d, AHandReachesAndTheFeetStay) {
  Stage s;
  const Vec3 goal = s.figure.at("LeftHand") + Vec3(0, 0.25f, -0.2f);
  const Vec3 left = s.figure.at("LeftFoot"), right = s.figure.at("RightFoot");
  const float forearm = s.figure.length("LeftForeArm", "LeftHand");
  s.ik->setLeftHandTarget(PhRef<PhNode3d>(s.target(goal)));
  s.step();
  EXPECT_NE(s.ik->getStatus().message.find("Reached"), std::string::npos)
      << s.ik->getStatus().message;
  EXPECT_LT((s.figure.at("LeftHand") - goal).norm(), 1e-3f);
  EXPECT_LT((s.figure.at("LeftFoot") - left).norm(), 1e-3f);
  EXPECT_LT((s.figure.at("RightFoot") - right).norm(), 1e-3f);
  EXPECT_NEAR(s.figure.length("LeftForeArm", "LeftHand"), forearm, 1e-4f);
  // Bent with the hand forward of the elbow: an elbow pointing back.
  EXPECT_LT(s.figure.at("LeftHand").z(), s.figure.at("LeftForeArm").z());
}

// A hand on the floor in front: the hips come down, the knees bend forward,
// and the feet do not move.
TEST(PhFullBodyIkComponent3d, ReachingForTheFloorBendsTheKnees) {
  Stage s;
  const Vec3 goal(0.15f, 0.2f, -0.35f);
  const Vec3 left = s.figure.at("LeftFoot"), right = s.figure.at("RightFoot");
  const float hips = s.figure.at("Hips").y();
  const float shin = s.figure.length("LeftLeg", "LeftFoot");
  s.ik->setLeftHandTarget(PhRef<PhNode3d>(s.target(goal)));
  s.step();
  EXPECT_LT((s.figure.at("LeftHand") - goal).norm(), 0.01f)
      << s.ik->getStatus().message;
  EXPECT_LT((s.figure.at("LeftFoot") - left).norm(), 2e-3f);
  EXPECT_LT((s.figure.at("RightFoot") - right).norm(), 2e-3f);
  EXPECT_LT(s.figure.at("Hips").y(), hips - 0.05f);
  for (const char *side : {"Left", "Right"}) {
    const std::string sd(side);
    // Bent the way the toes point if at all -- the knee out from the line hip
    // to ankle towards them, never back -- and the left, under the reaching
    // hand, bent.
    const Vec3 hip = s.figure.at(sd + "UpLeg"), knee = s.figure.at(sd + "Leg"),
               ankle = s.figure.at(sd + "Foot");
    const Vec3 line = (ankle - hip).normalized();
    const Vec3 out = (knee - hip) - line * (knee - hip).dot(line);
    const Vec3 toes = s.figure.at(sd + "ToeBase") - ankle;
    if (sd == "Left")
      EXPECT_GT(out.norm(), 0.01f);
    if (out.norm() > 1e-3f)
      EXPECT_GT(out.normalized().dot(toes.normalized()), 0.5f) << side;
  }
  EXPECT_NEAR(s.figure.length("LeftLeg", "LeftFoot"), shin, 1e-4f);
}

// What is saved is the figure's own pose; off, it stands as it did. Many
// steps on it stays where it got to, reading the pose under it each step.
TEST(PhFullBodyIkComponent3d, LeavesThePoseUnderItAlone) {
  Stage s;
  PhNode3d *arm = s.figure.bones["LeftArm"];
  const PhQuaternionf rest = arm->transform().rotation();
  const Vec3 goal = s.figure.at("LeftHand") + Vec3(0.1f, 0.3f, -0.25f);
  s.ik->setLeftHandTarget(PhRef<PhNode3d>(s.target(goal)));
  s.step(6);
  EXPECT_LT((s.figure.at("LeftHand") - goal).norm(), 1e-3f);
  ASSERT_NE(arm->savedPose(), nullptr);
  EXPECT_GT(
      std::abs(arm->savedPose()->rotation().toEigen().dot(rest.toEigen())),
      1.0f - 1e-6f);

  // Half weight stays half.
  s.ik->setWeight(0.5);
  s.step();
  const Vec3 half = s.figure.at("LeftHand");
  s.step(5);
  EXPECT_LT((s.figure.at("LeftHand") - half).norm(), 1e-5f);

  s.ik->setEnabled(false);
  EXPECT_GT(std::abs(arm->transform().rotation().toEigen().dot(rest.toEigen())),
            1.0f - 1e-6f);
  EXPECT_EQ(arm->savedPose(), nullptr);
}

// Out of reach, the body leans as far as it goes and says how far short.
TEST(PhFullBodyIkComponent3d, SaysHowFarShortItIs) {
  Stage s;
  s.ik->setRightHandTarget(PhRef<PhNode3d>(s.target(Vec3(-3, 1.2f, 0))));
  s.step();
  EXPECT_NE(s.ik->getStatus().message.find("mm from the farthest"),
            std::string::npos)
      << s.ik->getStatus().message;
  EXPECT_LT(s.figure.at("RightHand").x(), -0.5f);
  for (const char *foot : {"LeftFoot", "RightFoot"})
    EXPECT_TRUE(s.figure.at(foot).allFinite());
}

// Create Targets puts one on each hand, foot and the head: nothing moves
// until they do, and it undoes as one step.
TEST(PhFullBodyIkComponent3d, CreateTargetsPutsOneOnEachEnd) {
  Stage s;
  const Vec3 hand = s.figure.at("RightHand");
  PhCreateFullBodyTargetsCommand command(s.ik);
  command.execute();
  for (PhFullBodyEffector e :
       {PhFullBodyEffector::Head, PhFullBodyEffector::LeftHand,
        PhFullBodyEffector::RightHand, PhFullBodyEffector::LeftFoot,
        PhFullBodyEffector::RightFoot})
    ASSERT_NE(s.ik->getEffectorTarget(e).get(), nullptr);
  EXPECT_EQ(s.ik->getHipsTarget().get(), nullptr);
  PhNode3d *target = s.ik->getRightHandTarget().get();
  EXPECT_EQ(target->getName(), "Right Hand Target");
  EXPECT_EQ(target->getParent(), s.world);
  s.step();
  EXPECT_LT((s.figure.at("RightHand") - hand).norm(), 1e-3f);
  // Dragged, the hand follows.
  target->transform().setPosition(
      PhVector3f(Vec3(hand + Vec3(0, 0.2f, -0.15f))));
  s.step();
  EXPECT_LT((s.figure.at("RightHand") - (hand + Vec3(0, 0.2f, -0.15f))).norm(),
            1e-3f);

  command.undo();
  EXPECT_EQ(s.ik->getRightHandTarget().get(), nullptr);
  EXPECT_EQ(s.world->findByPath("Right Hand Target"), nullptr);
}
