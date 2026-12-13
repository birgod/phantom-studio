#include "animation/PhAnimationPlayer.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhFootPlacementComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"

#include <cstdlib>
#include <map>
#include <numbers>
#include <string>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;

Vec3 worldOf(const PhNode3d &node) {
  return node.getWorldMatrix().toEigen().topRightCorner<3, 1>();
}

// A figure standing on its floor (its root's y = 0): legs straight down from
// the hips at 0.95, knees a little forward (-z, the way it faces), ankles
// 0.08 up, toes forward on the floor.
struct Figure {
  PhNode3d *root = nullptr;
  std::map<std::string, PhNode3d *> bones;

  explicit Figure(PhNode3d &parent) {
    root = parent.createChild("Character");
    PhNode3d *hips = add(root, "Hips", {0, 0.95f, 0});
    PhNode3d *spine = add(hips, "Spine", {0, 0.2f, 0});
    PhNode3d *neck = add(spine, "Neck", {0, 0.35f, 0});
    add(neck, "Head", {0, 0.1f, 0});
    for (const char *side : {"Left", "Right"}) {
      const float x = std::string(side) == "Left" ? 0.1f : -0.1f;
      PhNode3d *up = add(hips, std::string(side) + "UpLeg", {x, -0.05f, 0});
      PhNode3d *leg = add(up, std::string(side) + "Leg", {0, -0.42f, -0.02f});
      PhNode3d *foot = add(leg, std::string(side) + "Foot", {0, -0.4f, 0.02f});
      add(foot, std::string(side) + "ToeBase", {0, -0.08f, -0.12f});
    }
  }

  PhNode3d *add(PhNode3d *parent, const std::string &name, const Vec3 &at) {
    PhNode3d *node = parent->createChild(name);
    node->transform().setPosition(PhVector3f(at));
    bones[name] = node;
    return node;
  }
  Vec3 at(const std::string &name) const { return worldOf(*bones.at(name)); }
};

// A box of ground, its top at `top`, centred at (x, z).
PhNode3d *ground(PhNode3d &parent, float x, float z, float top, float width,
                 float depth, float slope = 0.0f) {
  PhNode3d *node = parent.createChild("Ground");
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(width, 0.2f, depth))));
  node->addComponent(mesh);
  node->transform().setRotation(
      PhQuaternionf(Quat(Eigen::AngleAxisf(slope, Vec3::UnitX()))));
  // The box's top face through (x, top, z), however it is tipped.
  const Vec3 down =
      Quat(Eigen::AngleAxisf(slope, Vec3::UnitX())) * Vec3(0, -0.1f, 0);
  node->transform().setPosition(PhVector3f(Vec3(x, top, z) + down));
  return node;
}

struct Stage {
  PhScene3d scene;
  PhNode3d *world = scene.getRootNode();
  Figure figure{*world};
  PhFootPlacementComponent3d *feet = nullptr;

  Stage() {
    auto component = std::make_shared<PhFootPlacementComponent3d>();
    feet = component.get();
    figure.root->addComponent(component);
    feet->setSmoothing(0.0);
  }
  ~Stage() { world->sceneUnload(); }
  void step() {
    world->sceneLoad();
    feet->sceneUpdateContent();
  }
};

constexpr float kTolerance = 1e-3f;

} // namespace

// On level ground at its own floor, nothing moves -- and its own geometry,
// however near its feet, is not ground.
TEST(PhFootPlacementComponent3d, StandsAsItIsOnItsOwnFloor) {
  Stage s;
  ground(*s.world, 0, 0, 0.0f, 4, 4);
  ground(*s.figure.root, 0.1f, 0, 0.05f, 0.2f, 0.3f); // a shoe, its own
  const Vec3 hips = s.figure.at("Hips");
  const Vec3 left = s.figure.at("LeftFoot");
  s.step();
  EXPECT_LT((s.figure.at("Hips") - hips).norm(), kTolerance);
  EXPECT_LT((s.figure.at("LeftFoot") - left).norm(), kTolerance);
  EXPECT_NE(s.feet->getStatus().message.find("Left +0.0 cm"), std::string::npos)
      << s.feet->getStatus().message;
}

// A step under one foot: that foot goes up onto it, its knee bending; the
// hips stay, since the other foot is still on the floor.
TEST(PhFootPlacementComponent3d, AFootStepsUpAndItsKneeBends) {
  Stage s;
  ground(*s.world, 0, 0, 0.0f, 4, 4);
  ground(*s.world, 0.1f, 0, 0.2f, 0.15f, 0.4f); // under the left foot
  const Vec3 hips = s.figure.at("Hips");
  const Vec3 left = s.figure.at("LeftFoot");
  const Vec3 right = s.figure.at("RightFoot");
  const float thigh =
      (s.figure.at("LeftLeg") - s.figure.at("LeftUpLeg")).norm();
  s.step();
  EXPECT_LT((s.figure.at("LeftFoot") - (left + Vec3(0, 0.2f, 0))).norm(),
            kTolerance)
      << s.feet->getStatus().message;
  EXPECT_LT((s.figure.at("RightFoot") - right).norm(), kTolerance);
  EXPECT_LT((s.figure.at("Hips") - hips).norm(), kTolerance);
  EXPECT_NEAR((s.figure.at("LeftLeg") - s.figure.at("LeftUpLeg")).norm(), thigh,
              1e-4f)
      << "the bones keep their lengths";
  // Bent forward, the way it already bent.
  EXPECT_LT(s.figure.at("LeftLeg").z(), s.figure.at("LeftUpLeg").z());
}

// Ground lower under one foot: the hips come down so that foot reaches it,
// and the other leg bends to stay where it stands.
TEST(PhFootPlacementComponent3d, TheHipsComeDownForTheLowerFoot) {
  Stage s;
  ground(*s.world, 0.5f, 0, 0.0f, 1.0f, 4);    // left half at the floor
  ground(*s.world, -0.5f, 0, -0.15f, 1.0f, 4); // right half lower
  const Vec3 hips = s.figure.at("Hips");
  const Vec3 left = s.figure.at("LeftFoot");
  const Vec3 right = s.figure.at("RightFoot");
  s.step();
  EXPECT_LT((s.figure.at("Hips") - (hips - Vec3(0, 0.15f, 0))).norm(),
            kTolerance);
  EXPECT_LT((s.figure.at("RightFoot") - (right - Vec3(0, 0.15f, 0))).norm(),
            kTolerance);
  EXPECT_LT((s.figure.at("LeftFoot") - left).norm(), kTolerance)
      << s.feet->getStatus().message;

  // Without moving the hips, the lower foot is as far down as the leg goes.
  s.feet->setMoveHips(false);
  s.step();
  EXPECT_LT((s.figure.at("Hips") - hips).norm(), kTolerance);
  EXPECT_NE(s.feet->getStatus().message.find("short"), std::string::npos)
      << s.feet->getStatus().message;
}

// On a slope a planted foot tips to lie on it, but no further than it may.
TEST(PhFootPlacementComponent3d, APlantedFootLiesOnASlope) {
  Stage s;
  const float slope = 0.25f; // radians, toes (-z) uphill
  ground(*s.world, 0, 0, 0.0f, 4, 4, slope);
  const Vec3 toes0 = s.figure.at("LeftToeBase") - s.figure.at("LeftFoot");
  s.step();
  const Vec3 toes = s.figure.at("LeftToeBase") - s.figure.at("LeftFoot");
  const Quat tipped(Eigen::AngleAxisf(slope, Vec3::UnitX()));
  EXPECT_LT((toes - tipped * toes0).norm(), kTolerance)
      << s.feet->getStatus().message;

  s.feet->setMaxFootAngle(10.0);
  s.step();
  const Quat limited(Eigen::AngleAxisf(
      10.0f * std::numbers::pi_v<float> / 180.0f, Vec3::UnitX()));
  EXPECT_LT(
      (s.figure.at("LeftToeBase") - s.figure.at("LeftFoot") - limited * toes0)
          .norm(),
      kTolerance);
}

// What is saved is the pose under it, and switched off it stands as it did.
// Planting: feet the pose under has in the air come down, the hips with
// them; feet it has through the floor bend their knees, the hips left.
TEST(PhFootPlacementComponent3d, PlantedFeetStandOnTheGroundAtTheirRestHeight) {
  Stage s;
  ground(*s.world, 0, 0, 0.0f, 4, 4);
  s.feet->setPlantFeet(true);
  s.step(); // at rest: ankles 0.08 up
  const float ankle = s.figure.at("LeftFoot").y();
  const float thigh =
      (s.figure.at("LeftLeg") - s.figure.at("LeftUpLeg")).norm();
  PhNode3d *hips = s.figure.bones.at("Hips");

  hips->transform().setPosition(PhVector3f(Vec3(0, 1.05f, 0)));
  s.step();
  EXPECT_NEAR(s.figure.at("LeftFoot").y(), ankle, kTolerance)
      << s.feet->getStatus().message;
  EXPECT_NEAR(s.figure.at("RightFoot").y(), ankle, kTolerance);
  EXPECT_NEAR(s.figure.at("Hips").y(), 0.95f, kTolerance);

  hips->transform().setPosition(PhVector3f(Vec3(0, 0.8f, 0)));
  s.step();
  EXPECT_NEAR(s.figure.at("LeftFoot").y(), ankle, kTolerance)
      << s.feet->getStatus().message;
  EXPECT_NEAR(s.figure.at("Hips").y(), 0.8f, kTolerance);
  EXPECT_NEAR((s.figure.at("LeftLeg") - s.figure.at("LeftUpLeg")).norm(), thigh,
              1e-4f);
  EXPECT_LT(s.figure.at("LeftLeg").z(), s.figure.at("LeftUpLeg").z() - 0.1f)
      << "the knee bends forward";

  // Not planting, the pose under keeps its feet where it has them.
  s.feet->setPlantFeet(false);
  s.step();
  EXPECT_NEAR(s.figure.at("LeftFoot").y(), ankle - 0.15f, kTolerance);
}

TEST(PhFootPlacementComponent3d, LeavesThePoseUnderItAlone) {
  Stage s;
  ground(*s.world, 0, 0, -0.1f, 4, 4);
  PhNode3d *hips = s.figure.bones.at("Hips");
  const PhVector3f under = hips->transform().position();
  s.step();
  EXPECT_NEAR(s.figure.at("Hips").y(), 0.85f, kTolerance);
  ASSERT_NE(hips->savedPose(), nullptr);
  EXPECT_LT((hips->savedPose()->position().toEigen() - under.toEigen()).norm(),
            1e-6f);

  // Again and again: it does not sink a little more each step.
  for (int i = 0; i < 5; ++i)
    s.feet->sceneUpdateContent();
  EXPECT_NEAR(s.figure.at("Hips").y(), 0.85f, kTolerance);

  s.feet->setEnabled(false);
  EXPECT_LT((hips->transform().position().toEigen() - under.toEigen()).norm(),
            1e-6f);
  EXPECT_EQ(hips->savedPose(), nullptr);
}

// Two layers, one turning a node and the next moving it: the move is not read
// back as the pose under it when the turn changes, so it does not pile up.
TEST(PhPoseOverride3d, ARotationAndAPositionLayerDoNotPileUp) {
  PhNode3d node{"Hips"};
  node.transform().setPosition(PhVector3f(0, 1, 0));
  PhPoseOverride3d turn, move;
  for (int i = 0; i < 10; ++i) {
    turn.under(node);
    turn.write(node,
               PhQuaternionf(Quat(Eigen::AngleAxisf(0.1f * i, Vec3::UnitY()))));
    move.under(node);
    const PhVector3f at = move.underPosition(node);
    move.write(node, node.transform().rotation(),
               PhVector3f(at.x(), at.y() - 0.1f, at.z()));
  }
  EXPECT_NEAR(node.transform().position().y(), 0.9f, 1e-6f);
}

// A real rig (Mixamo's, joints turned every which way) dancing over a step
// 15 cm high on its left (+x): at every moment each foot is exactly as far
// above the ground under it as the dance put it above the floor, and the legs
// keep their lengths. PHANTOM_SKINNED_FBX names the file.
TEST(PhFootPlacementComponent3d, ARealRigDancesOverAStep) {
  const char *path = std::getenv("PHANTOM_SKINNED_FBX");
  if (!path || !*path)
    GTEST_SKIP() << "PHANTOM_SKINNED_FBX is not set";
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(path));
  ASSERT_FALSE(container->getAnimations().empty());

  PhScene3d scene;
  PhNode3d *world = scene.getRootNode();
  PhNode3d *character =
      world->addChild(PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(character, nullptr);
  constexpr float kStep = 0.15f;
  ground(*world, -2.0f, 0, 0.0f, 4, 6); // the floor, right of x = 0
  ground(*world, 2.0f, 0, kStep, 4, 6); // the step, left of it
  const auto groundAt = [&](float x) { return x > 0.0f ? kStep : 0.0f; };

  PhHumanoidMap3d map;
  const PhHumanoidFigure3d figure = map.resolve(*character);
  const auto node = [&](PhHumanoidBone b) {
    return figure.nodes[static_cast<size_t>(b)];
  };
  PhNode3d *feetNodes[2] = {node(PhHumanoidBone::LeftFoot),
                            node(PhHumanoidBone::RightFoot)};
  PhNode3d *knees[2] = {node(PhHumanoidBone::LeftLowerLeg),
                        node(PhHumanoidBone::RightLowerLeg)};
  PhNode3d *thighs[2] = {node(PhHumanoidBone::LeftUpperLeg),
                         node(PhHumanoidBone::RightUpperLeg)};
  for (int s = 0; s < 2; ++s)
    ASSERT_TRUE(feetNodes[s] && knees[s] && thighs[s]);

  auto component = std::make_shared<PhFootPlacementComponent3d>();
  PhFootPlacementComponent3d *feet = component.get();
  character->addComponent(component);
  feet->setSmoothing(0.0);
  world->sceneLoad();
  feet->sceneUpdateContent(); // taken up at rest, as in the editor

  PhAnimationPlayer player;
  player.setClip(container->getAnimations()[0].clip->clip());
  const auto findNode = [&](const std::string &p) -> PhObject * {
    return character->findByPath(p);
  };
  int checked = 0;
  for (double time = 0.0; time < 6.0; time += 0.25) {
    player.setTime(time);
    player.evaluate(nullptr, findNode);
    Vec3 under[2];
    float shin[2], thigh[2];
    for (int s = 0; s < 2; ++s) {
      under[s] = worldOf(*feetNodes[s]);
      shin[s] = (worldOf(*feetNodes[s]) - worldOf(*knees[s])).norm();
      thigh[s] = (worldOf(*knees[s]) - worldOf(*thighs[s])).norm();
    }
    feet->sceneUpdateContent();
    for (int s = 0; s < 2; ++s) {
      if (std::abs(under[s].x()) < 0.05f)
        continue; // over the step's edge: either height is fair
      const Vec3 expected = under[s] + Vec3(0, groundAt(under[s].x()), 0);
      EXPECT_LT((worldOf(*feetNodes[s]) - expected).norm(), 2e-3f)
          << (s ? "right" : "left") << " foot at " << time
          << " s: " << feet->getStatus().message;
      EXPECT_NEAR((worldOf(*feetNodes[s]) - worldOf(*knees[s])).norm(), shin[s],
                  1e-4f);
      EXPECT_NEAR((worldOf(*knees[s]) - worldOf(*thighs[s])).norm(), thigh[s],
                  1e-4f);
      ++checked;
    }
  }
  EXPECT_GT(checked, 20);
  world->sceneUnload();
}

// Layers on layers save the pose under the lowest: the one above's pose under
// is the lower one's output (live motion), not the figure's pose.
TEST(PhPoseOverride3d, LayersSaveThePoseUnderTheLowest) {
  PhNode3d node{"Hips"};
  node.transform().setPosition(PhVector3f(0, 1, 0));
  const PhQuaternionf authored = node.transform().rotation();
  PhPoseOverride3d lower, upper;
  for (int i = 1; i <= 3; ++i) {
    upper.peel(); // as the scene does before the content pass, top first
    lower.peel();
    lower.under(node);
    lower.write(
        node, PhQuaternionf(Quat(Eigen::AngleAxisf(0.2f * i, Vec3::UnitY()))));
    upper.under(node);
    upper.write(node, node.transform().rotation(), PhVector3f(0, 0.9f, 0));
  }
  ASSERT_NE(node.savedPose(), nullptr);
  EXPECT_TRUE(node.savedPose()->rotation().toEigen().isApprox(
      authored.toEigen(), 1e-6f));
  EXPECT_NEAR(node.savedPose()->position().y(), 1.0f, 1e-6f);

  upper.release(); // the lower one still says what is saved
  ASSERT_NE(node.savedPose(), nullptr);
  lower.release();
  EXPECT_EQ(node.savedPose(), nullptr);
}

namespace {

// A layer under foot placement that sways the hips (turning only, a little
// more each step), as a retarget turns them.
class Sway : public PhComponent3d {
public:
  PhNode3d *hips = nullptr;
  int steps = 0;
  PhPoseOverride3d pose;
  void onUpdateContent() override {
    pose.under(*hips);
    pose.write(*hips, PhQuaternionf(Quat(
                          Eigen::AngleAxisf(0.05f * ++steps, Vec3::UnitY()))));
  }
  void peelPose() override { pose.peel(); }
};

} // namespace

// Through the scene's content pass, layer on layer: the hips foot placement
// lowers do not sink further each step as the layer under turns them, and
// what is saved is the figure's own pose, not the motion over it.
TEST(PhFootPlacementComponent3d, OverAnotherLayerItNeitherSinksNorIsSaved) {
  Stage s;
  ground(*s.world, 0, 0, -0.1f, 4, 4);
  PhNode3d *hips = s.figure.bones.at("Hips");
  const PhVector3f authored = hips->transform().position();
  auto sway = std::make_shared<Sway>();
  sway->hips = hips;
  // Before foot placement on the node, so its content runs first.
  s.figure.root->insertComponent(sway, 0);
  s.world->sceneLoad();
  for (int i = 0; i < 10; ++i)
    s.scene.updateContent();
  EXPECT_NEAR(s.figure.at("Hips").y(), 0.85f, kTolerance)
      << s.feet->getStatus().message;
  ASSERT_NE(hips->savedPose(), nullptr);
  EXPECT_LT(
      (hips->savedPose()->position().toEigen() - authored.toEigen()).norm(),
      1e-6f);
  EXPECT_TRUE(hips->savedPose()->rotation().toEigen().isApprox(Quat::Identity(),
                                                               1e-6f));
}

// A layer under lets go for a while (a performer out of view) and comes back:
// the one above, which said what is saved meanwhile, does not go on saving
// its pose under -- the motion of the one that came back.
TEST(PhPoseOverride3d, ALowerLayerComingBackSavesAgain) {
  PhNode3d node{"Hips"};
  const PhQuaternionf authored = node.transform().rotation();
  PhPoseOverride3d lower, upper;
  const auto step = [&](bool lowerActive, float angle) {
    upper.peel();
    lower.peel();
    if (lowerActive) {
      lower.under(node);
      lower.write(node,
                  PhQuaternionf(Quat(Eigen::AngleAxisf(angle, Vec3::UnitY()))));
    } else {
      lower.release();
    }
    upper.under(node);
    upper.write(node, node.transform().rotation(), PhVector3f(0, -0.1f, 0));
  };
  step(true, 0.3f);
  step(false, 0.0f);
  step(true, 0.6f);
  step(true, 0.9f);
  ASSERT_NE(node.savedPose(), nullptr);
  EXPECT_TRUE(node.savedPose()->rotation().toEigen().isApprox(
      authored.toEigen(), 1e-6f));
}
