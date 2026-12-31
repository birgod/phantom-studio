#include "animation/PhAnimationPlayer.hpp"
#include "codec/3d/Ph3dCodec.hpp"
#include "codec/3d/PhBvh.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhPrimitiveMesh3d.hpp"
#include "os/PhFilePath.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhSceneContainer3dResource.hpp"
#include "resource/animation/PhAnimationClipResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScene3dArchive.hpp"
#include "scene/3d/components/PhAnimationComponent3d.hpp"
#include "scene/3d/components/PhBonesComponent3d.hpp"
#include "scene/3d/components/PhFootPlacementComponent3d.hpp"
#include "scene/3d/components/PhHumanoidComponent3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMotionRecorderComponent3d.hpp"
#include "scene/3d/components/PhRetargetComponent3d.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <random>
#include <sstream>
#include <thread>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Bone = PhHumanoidBone;
using Vec3 = Eigen::Vector3f;
using Quat = Eigen::Quaternionf;

constexpr float kPi = std::numbers::pi_v<float>;

std::filesystem::path scratch(const std::string &name) {
  static const std::string run = std::to_string(std::random_device{}());
  const auto dir =
      std::filesystem::temp_directory_path() / ("PhMotionCaptureTest_" + run);
  std::filesystem::create_directories(dir);
  return dir / name;
}

const char *kSmallBvh = R"(HIERARCHY
ROOT Hips
{
	OFFSET 0.00 0.00 0.00
	CHANNELS 6 Xposition Yposition Zposition Zrotation Xrotation Yrotation
	JOINT Chest
	{
		OFFSET 0.00 10.00 0.00
		CHANNELS 3 Zrotation Xrotation Yrotation
		End Site
		{
			OFFSET 0.00 20.00 0.00
		}
	}
}
MOTION
Frames: 2
Frame Time: 0.033333
0 90 0 0 0 0 90 0 0
5 90 0 0 0 0 0 90 0
)";

bool sameTurn(const PhQuaternionf &a, const PhQuaternionf &b,
              float tolerance = 1e-5f) {
  return std::abs(a.toEigen().dot(b.toEigen())) > 1.0f - tolerance;
}

// ── A figure built of nodes ────────────────────────────────────────────────

// Where each bone of a stick figure is: y up, facing -z, its left at +x.
std::map<Bone, Vec3> standing(float size, float armDrop) {
  std::map<Bone, Vec3> at;
  at[Bone::Hips] = {0, 1.0f, 0};
  at[Bone::Spine] = {0, 1.1f, 0};
  at[Bone::Chest] = {0, 1.25f, 0};
  at[Bone::UpperChest] = {0, 1.4f, 0};
  at[Bone::Neck] = {0, 1.5f, 0};
  at[Bone::Head] = {0, 1.6f, 0};
  for (bool right : {false, true}) {
    const float x = right ? -1.0f : 1.0f;
    const auto side = [&](Bone left) {
      return static_cast<Bone>(static_cast<size_t>(left) + (right ? 4 : 0));
    };
    const Vec3 shoulder(0.15f * x, 1.45f, 0);
    const Vec3 along(std::cos(armDrop) * x, -std::sin(armDrop), 0);
    at[side(Bone::LeftShoulder)] = {0.05f * x, 1.45f, 0};
    at[side(Bone::LeftUpperArm)] = shoulder;
    at[side(Bone::LeftLowerArm)] = shoulder + 0.3f * along;
    at[side(Bone::LeftHand)] = shoulder + 0.55f * along;
    at[side(Bone::LeftUpperLeg)] = {0.1f * x, 0.95f, 0};
    at[side(Bone::LeftLowerLeg)] = {0.1f * x, 0.5f, 0};
    at[side(Bone::LeftFoot)] = {0.1f * x, 0.08f, 0};
    at[side(Bone::LeftToes)] = {0.1f * x, 0.0f, -0.12f};
  }
  for (auto &[bone, p] : at)
    p *= size;
  return at;
}

const std::map<Bone, std::string> kMixamoNames = {
    {Bone::Hips, "mixamorig:Hips"},
    {Bone::Spine, "mixamorig:Spine"},
    {Bone::Chest, "mixamorig:Spine1"},
    {Bone::UpperChest, "mixamorig:Spine2"},
    {Bone::Neck, "mixamorig:Neck"},
    {Bone::Head, "mixamorig:Head"},
    {Bone::LeftShoulder, "mixamorig:LeftShoulder"},
    {Bone::LeftUpperArm, "mixamorig:LeftArm"},
    {Bone::LeftLowerArm, "mixamorig:LeftForeArm"},
    {Bone::LeftHand, "mixamorig:LeftHand"},
    {Bone::RightShoulder, "mixamorig:RightShoulder"},
    {Bone::RightUpperArm, "mixamorig:RightArm"},
    {Bone::RightLowerArm, "mixamorig:RightForeArm"},
    {Bone::RightHand, "mixamorig:RightHand"},
    {Bone::LeftUpperLeg, "mixamorig:LeftUpLeg"},
    {Bone::LeftLowerLeg, "mixamorig:LeftLeg"},
    {Bone::LeftFoot, "mixamorig:LeftFoot"},
    {Bone::LeftToes, "mixamorig:LeftToeBase"},
    {Bone::RightUpperLeg, "mixamorig:RightUpLeg"},
    {Bone::RightLowerLeg, "mixamorig:RightLeg"},
    {Bone::RightFoot, "mixamorig:RightFoot"},
    {Bone::RightToes, "mixamorig:RightToeBase"},
};

const std::map<Bone, std::string> kCmuNames = {
    {Bone::Hips, "Hips"},
    {Bone::Spine, "LowerBack"},
    {Bone::Chest, "Spine"},
    {Bone::UpperChest, "Spine1"},
    {Bone::Neck, "Neck"},
    {Bone::Head, "Head"},
    {Bone::LeftShoulder, "LeftShoulder"},
    {Bone::LeftUpperArm, "LeftArm"},
    {Bone::LeftLowerArm, "LeftForeArm"},
    {Bone::LeftHand, "LeftHand"},
    {Bone::RightShoulder, "RightShoulder"},
    {Bone::RightUpperArm, "RightArm"},
    {Bone::RightLowerArm, "RightForeArm"},
    {Bone::RightHand, "RightHand"},
    {Bone::LeftUpperLeg, "LeftUpLeg"},
    {Bone::LeftLowerLeg, "LeftLeg"},
    {Bone::LeftFoot, "LeftFoot"},
    {Bone::LeftToes, "LeftToeBase"},
    {Bone::RightUpperLeg, "RightUpLeg"},
    {Bone::RightLowerLeg, "RightLeg"},
    {Bone::RightFoot, "RightFoot"},
    {Bone::RightToes, "RightToeBase"},
};

// The figure as nodes under `root`, each bone where `at` puts it in the
// root's frame, its joint turned at random when `seed` is set (as rigs orient
// joints as they like).
std::map<Bone, PhNode3d *> build(PhNode3d &root, const std::map<Bone, Vec3> &at,
                                 const std::map<Bone, std::string> &names,
                                 unsigned seed = 0) {
  std::mt19937 random(seed);
  std::uniform_real_distribution<float> angle(-kPi, kPi);
  std::map<Bone, PhNode3d *> nodes;
  std::map<Bone, Quat> world;
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b) {
    const Bone bone = static_cast<Bone>(b);
    if (!at.contains(bone) || !names.contains(bone))
      continue;
    Bone parent = phHumanoidParent(bone);
    while (parent != Bone::Count && !nodes.contains(parent))
      parent = phHumanoidParent(parent);
    PhNode3d *under = parent == Bone::Count ? &root : nodes[parent];
    const Vec3 from = parent == Bone::Count ? Vec3::Zero() : at.at(parent);
    const Quat parentWorld =
        parent == Bone::Count ? Quat::Identity() : world[parent];
    const Quat turned =
        seed ? Quat(Eigen::AngleAxisf(angle(random), Vec3::UnitX()) *
                    Eigen::AngleAxisf(angle(random), Vec3::UnitY()))
             : Quat::Identity();
    PhNode3d *node = under->createChild(names.at(bone));
    node->transform().setPosition(
        PhVector3f(Vec3(parentWorld.inverse() * (at.at(bone) - from))));
    node->transform().setRotation(
        PhQuaternionf(Quat(parentWorld.inverse() * turned)));
    world[bone] = turned;
    nodes[bone] = node;
  }
  return nodes;
}

Vec3 inFrame(const PhNode3d &root, const PhNode3d &node) {
  const Eigen::Matrix4f m =
      root.worldMatrix().toEigen().inverse() * node.worldMatrix().toEigen();
  return m.topRightCorner<3, 1>();
}

Vec3 bone(const PhNode3d &root, const PhNode3d *from, const PhNode3d *to) {
  return (inFrame(root, *to) - inFrame(root, *from)).normalized();
}

Quat rotationOf(const PhMatrix4f &world) {
  return PhTransformf(world).rotation().toEigen().normalized();
}

// atan2 rather than acos: in floats acos cannot tell anything under 3.5e-4
// rad from 0.
float angle(const Vec3 &a, const Vec3 &b) {
  return std::atan2(a.cross(b).norm(), a.dot(b));
}

// Turns a node about its own joint by `turn`, given in the root's frame.
void turnInFrame(const PhNode3d &root, PhNode3d &node, const Quat &turn) {
  const Quat parent =
      PhTransformf(
          PhMatrix4f(Eigen::Matrix4f(root.worldMatrix().toEigen().inverse() *
                                     node.parent()->worldMatrix().toEigen())))
          .rotation()
          .toEigen();
  node.transform().setRotation(
      PhQuaternionf(Quat(parent.inverse() * turn * parent *
                         node.transform().rotation().toEigen())));
}

// A device that measures a body: a Skeleton sensor, published by hand.
class FakeMocap : public PhSensorSourceResource {
public:
  std::shared_ptr<PhSkeletonSensor> skeleton =
      std::make_shared<PhSkeletonSensor>("Body");
  FakeMocap() { setSensors({skeleton}); }
};

} // namespace

// ── BVH ───────────────────────────────────────────────────────────────────

TEST(PhBvh, ReadsTheSkeletonAndTheTakeIntoTheEnginesFrame) {
  PhBvhTake take;
  std::string error;
  ASSERT_TRUE(phDecodeBvh(kSmallBvh, take, 0.0, &error)) << error;
  ASSERT_EQ(take.joints.size(), 3u);
  EXPECT_EQ(take.joints[0].name, "Hips");
  EXPECT_TRUE(take.joints[0].positions);
  EXPECT_FALSE(take.joints[1].positions);
  EXPECT_TRUE(take.joints[2].endSite);
  EXPECT_EQ(take.joints[2].parent, 1);
  // Thirty units across: centimetres.
  EXPECT_LT((take.joints[1].offset.toEigen() - Vec3(0, 0.1f, 0)).norm(), 1e-6f);
  ASSERT_EQ(take.frameCount(), 2u);
  EXPECT_NEAR(take.frameTime, 0.033333, 1e-9);
  EXPECT_LT((take.positions[0][0].toEigen() - Vec3(0, 0.9f, 0)).norm(), 1e-6f);
  EXPECT_LT((take.positions[1][0].toEigen() - Vec3(0.05f, 0.9f, 0)).norm(),
            1e-6f);
  // A quarter turn about Z takes x to y, in the file as in the engine.
  EXPECT_LT((take.rotations[0][1].rotate(PhVector3f::UnitX()).toEigen() -
             Vec3::UnitY())
                .norm(),
            1e-6f);
  // About X it takes the file's y to its z -- the engine's -z.
  EXPECT_LT((take.rotations[1][1].rotate(PhVector3f::UnitY()).toEigen() -
             Vec3(0, 0, -1))
                .norm(),
            1e-6f);
}

TEST(PhBvh, SaysWhatIsWrong) {
  PhBvhTake take;
  std::string error;
  EXPECT_FALSE(phDecodeBvh("ply\nformat ascii", take, 0.0, &error));
  EXPECT_NE(error.find("HIERARCHY"), std::string::npos);
  std::string cut = kSmallBvh;
  cut.resize(cut.size() - 8);
  EXPECT_FALSE(phDecodeBvh(cut, take, 0.0, &error));
  EXPECT_NE(error.find("cut short"), std::string::npos) << error;
}

TEST(PhBvh, WritesWhatItReadsAndKeepsTurnsUnbroken) {
  PhBvhTake take;
  take.frameTime = 1.0 / 24.0;
  take.joints = {{"Hips", -1, PhVector3f(0, 1, 0)},
                 {"Spine", 0, PhVector3f(0, 0.2f, 0.01f)},
                 {"Spine_End", 1, PhVector3f(0, 0.3f, 0), true}};
  take.joints[1].positions = true;
  std::mt19937 random(5);
  std::uniform_real_distribution<float> unit(-1.0f, 1.0f);
  for (int f = 0; f < 48; ++f) {
    // Two whole turns about up over the take.
    const float spin = static_cast<float>(f) / 48.0f * 4.0f * kPi;
    const Quat wobble(Eigen::AngleAxisf(
        unit(random), Vec3(unit(random), unit(random), 1).normalized()));
    take.rotations.push_back(
        {PhQuaternionf(Quat(Eigen::AngleAxisf(spin, Vec3::UnitY()))),
         PhQuaternionf(wobble), PhQuaternionf::Identity()});
    take.positions.push_back({PhVector3f(0.01f * f, 1, -0.02f * f),
                              PhVector3f(0, 0.2f + 0.001f * f, 0.01f),
                              take.joints[2].offset});
  }
  const std::string text = phEncodeBvh(take);
  PhBvhTake back;
  std::string error;
  ASSERT_TRUE(phDecodeBvh(text, back, 0.01, &error)) << error;
  ASSERT_EQ(back.joints.size(), 3u);
  EXPECT_TRUE(back.joints[1].positions);
  EXPECT_TRUE(back.joints[2].endSite);
  ASSERT_EQ(back.frameCount(), take.frameCount());
  EXPECT_NEAR(back.frameTime, take.frameTime, 1e-6);
  for (size_t f = 0; f < take.frameCount(); ++f)
    for (size_t j = 0; j < 2; ++j) {
      EXPECT_TRUE(sameTurn(back.rotations[f][j], take.rotations[f][j]))
          << "frame " << f << " joint " << j;
      EXPECT_LT(
          (back.positions[f][j].toEigen() - take.positions[f][j].toEigen())
              .norm(),
          1e-6f);
    }

  // The root's Y rotation column climbs without jumping back by 360.
  std::istringstream lines(text.substr(text.find("Frame Time:")));
  std::string line;
  std::getline(lines, line);
  double last = 0.0;
  for (int f = 0; std::getline(lines, line); ++f) {
    std::istringstream values(line);
    double v[6];
    for (double &x : v)
      values >> x;
    if (f > 0)
      EXPECT_LT(std::abs(v[5] - last), 30.0) << "frame " << f;
    last = v[5];
  }
}

TEST(PhBvh, ImportsAsAStillFigureWithItsSkeletonAndTake) {
  const auto path = scratch("Walk.bvh");
  std::ofstream(path) << kSmallBvh;
  Ph3dCodecInterface *codec = Ph3dCodecForExtension("bvh");
  ASSERT_NE(codec, nullptr);
  Ph3dDecodeResult result;
  ASSERT_TRUE(codec->decode(PhFilePath::toUtf8(path), result));
  ASSERT_EQ(result.nodes.size(), 3u);
  EXPECT_EQ(result.nodes[0].name, "Hips");
  EXPECT_EQ(result.nodes[1].parent, 0);
  ASSERT_EQ(result.animations.size(), 1u);
  EXPECT_EQ(result.animations[0].channels.size(), 3u);

  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(PhFilePath::toUtf8(path)));
  std::unique_ptr<PhNode3d> root(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(root, nullptr);
  ASSERT_EQ(root->childCount(), 1u);
  ASSERT_NE(root->findByPath("Hips/Chest"), nullptr);
  EXPECT_NE(root->getComponent<PhAnimationComponent3d>(), nullptr);
  // Nothing to draw: it shows its bones instead.
  EXPECT_NE(root->getComponent<PhBonesComponent3d>(), nullptr);

  PhAnimationPlayer player;
  player.setMix(container->animations()[0].clip->clip());
  player.setTime(0.0);
  player.evaluate(
      [&](const std::string &p) -> PhObject * { return root->findByPath(p); });
  EXPECT_LT((root->findByPath("Hips")->transform().position().toEigen() -
             Vec3(0, 0.9f, 0))
                .norm(),
            1e-5f);
}

// ── Retargeting in a scene ─────────────────────────────────────────────────

TEST(PhHumanoidComponent3d, GuessesAndTakesCorrections) {
  PhNode3d world{"World"};
  PhNode3d *figure = world.createChild("Figure");
  auto nodes = build(*figure, standing(1.0f, 0.0f), kMixamoNames);
  auto humanoid = std::make_shared<PhHumanoidComponent3d>();
  PhHumanoidComponent3d *h = humanoid.get();
  figure->addComponent(humanoid);
  world.loadNode();
  h->updateNodeContent();
  EXPECT_EQ(h->figure().nodes[static_cast<size_t>(Bone::LeftUpperArm)],
            nodes[Bone::LeftUpperArm]);
  EXPECT_EQ(h->mapping().at("leftUpperArm"), "mixamorig:LeftArm");
  EXPECT_NE(h->status().message.find("22 of 55"), std::string::npos)
      << h->status().message;
  // Told otherwise, it believes it; told nothing, it leaves a bone out.
  h->setBones({{"leftUpperArm", "mixamorig:LeftShoulder"}, {"head", ""}});
  EXPECT_EQ(h->figure().nodes[static_cast<size_t>(Bone::LeftUpperArm)],
            nodes[Bone::LeftShoulder]);
  EXPECT_EQ(h->figure().nodes[static_cast<size_t>(Bone::Head)], nullptr);
  h->updateNodeContent();
  EXPECT_NE(h->status().message.find("missing head"), std::string::npos)
      << h->status().message;
  world.unloadNode();
}

// In a scene, it looks again only when the tree or a name is another.
TEST(PhHumanoidComponent3d, InASceneItSeesWhatBecomesOfTheBones) {
  PhScene3d scene;
  PhNode3d *figure = scene.createNode("Figure");
  auto nodes = build(*figure, standing(1.0f, 0.0f), kMixamoNames);
  auto humanoid = std::make_shared<PhHumanoidComponent3d>();
  figure->addComponent(humanoid);
  const auto head = [&] {
    return humanoid->figure().nodes[static_cast<size_t>(Bone::Head)];
  };
  EXPECT_EQ(head(), nodes[Bone::Head]);
  EXPECT_EQ(humanoid->mapping().at("head"), "mixamorig:Head");
  const std::string name = nodes[Bone::Head]->name();
  nodes[Bone::Head]->setName("Something");
  EXPECT_NE(head(), nodes[Bone::Head]);
  EXPECT_FALSE(humanoid->mapping().contains("head"));
  nodes[Bone::Head]->setName(name);
  EXPECT_EQ(head(), nodes[Bone::Head]);
  EXPECT_EQ(humanoid->mapping().at("head"), name);
  nodes[Bone::Head]->parent()->takeChild(nodes[Bone::Head]);
  EXPECT_EQ(head(), nullptr);
}

TEST(PhRetargetComponent3d, AFigureOfOtherNamesAndJointsFollowsAnother) {
  PhNode3d world{"World"};
  PhNode3d *sourceRoot = world.createChild("Source");
  PhNode3d *targetRoot = world.createChild("Target");
  targetRoot->transform().setPosition(PhVector3f(3, 0, 0));
  auto source = build(*sourceRoot, standing(1.0f, 0.0f), kCmuNames);
  auto target = build(*targetRoot, standing(0.8f, kPi / 4.0f), kMixamoNames, 9);
  const PhQuaternionf restArm =
      target[Bone::LeftUpperArm]->transform().rotation();

  auto component = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = component.get();
  targetRoot->addComponent(component);
  retarget->setSource(PhRef<PhNode3d>(sourceRoot));
  world.loadNode();
  // Both taken up at rest, as in the editor.
  retarget->updateNodeContent();

  // The source raises its left arm forward, bends its elbow and leans.
  turnInFrame(*sourceRoot, *source[Bone::LeftUpperArm],
              Quat(Eigen::AngleAxisf(kPi / 2.0f, Vec3::UnitY())));
  turnInFrame(*sourceRoot, *source[Bone::LeftLowerArm],
              Quat(Eigen::AngleAxisf(0.9f, Vec3::UnitX())));
  turnInFrame(*sourceRoot, *source[Bone::Chest],
              Quat(Eigen::AngleAxisf(0.3f, Vec3::UnitX())));
  source[Bone::Hips]->transform().setPosition(PhVector3f(0.5f, 0.9f, 0));
  retarget->updateNodeContent();
  EXPECT_NE(retarget->status().message.find("Following 22 bones"),
            std::string::npos)
      << retarget->status().message;

  for (auto [from, to] : {std::pair{Bone::LeftUpperArm, Bone::LeftLowerArm},
                          std::pair{Bone::LeftLowerArm, Bone::LeftHand},
                          std::pair{Bone::RightUpperArm, Bone::RightLowerArm},
                          std::pair{Bone::UpperChest, Bone::Neck},
                          std::pair{Bone::LeftUpperLeg, Bone::LeftLowerLeg}})
    EXPECT_LT(angle(bone(*targetRoot, target[from], target[to]),
                    bone(*sourceRoot, source[from], source[to])),
              1e-4f)
        << phHumanoidBoneName(from);
  // The hips travel 0.8 as far, and stand 0.8 as high.
  EXPECT_LT(
      (inFrame(*targetRoot, *target[Bone::Hips]) - Vec3(0.4f, 0.72f, 0)).norm(),
      1e-4f);
  // What is saved is the pose under it.
  ASSERT_NE(target[Bone::LeftUpperArm]->savedPose(), nullptr);
  EXPECT_TRUE(
      sameTurn(target[Bone::LeftUpperArm]->savedPose()->rotation(), restArm));

  // Switched off, the figure stands as it did.
  retarget->setEnabled(false);
  EXPECT_TRUE(
      sameTurn(target[Bone::LeftUpperArm]->transform().rotation(), restArm));
  EXPECT_EQ(target[Bone::LeftUpperArm]->savedPose(), nullptr);
  world.unloadNode();
}

namespace {
// A thumb and an index finger on each hand, on from the forearm's line (the
// thumb a little forward, the way the figure faces), named as each tool
// names them.
void addFingers(std::map<Bone, Vec3> &at, std::map<Bone, std::string> &names,
                const std::string &prefix, float size) {
  for (bool right : {false, true}) {
    const std::string side = right ? "Right" : "Left";
    const Bone hand = right ? Bone::RightHand : Bone::LeftHand;
    const Bone lower = right ? Bone::RightLowerArm : Bone::LeftLowerArm;
    const Vec3 along = (at[hand] - at[lower]).normalized();
    const Vec3 forward(0, 0, -1);
    const auto finger = [&](Bone first, const char *name, const Vec3 &start,
                            const Vec3 &way, std::array<float, 3> lengths) {
      Vec3 p = start;
      for (int k = 0; k < 3; ++k) {
        const Bone b = static_cast<Bone>(static_cast<size_t>(first) + k);
        at[b] = p;
        names[b] = prefix + side + "Hand" + name + std::to_string(k + 1);
        p += way * lengths[k] * size;
      }
    };
    using B = PhHumanoidBone;
    finger(right ? B::RightIndexProximal : B::LeftIndexProximal, "Index",
           at[hand] + along * 0.08f * size, along, {0.04f, 0.03f, 0.025f});
    finger(right ? B::RightThumbMetacarpal : B::LeftThumbMetacarpal, "Thumb",
           at[hand] + (along * 0.02f + forward * 0.03f) * size,
           (along + forward).normalized(), {0.035f, 0.03f, 0.025f});
  }
}
} // namespace

// The fingers follow too: a curled index finger and a bent thumb, on a figure
// of other names, joint orientations, size and rest pose.
TEST(PhRetargetComponent3d, TheFingersFollow) {
  PhNode3d world{"World"};
  PhNode3d *sourceRoot = world.createChild("Source");
  PhNode3d *targetRoot = world.createChild("Target");
  auto sourceAt = standing(1.0f, 0.0f);
  auto sourceNames = kCmuNames;
  addFingers(sourceAt, sourceNames, "", 1.0f);
  auto targetAt = standing(0.8f, kPi / 4.0f);
  auto targetNames = kMixamoNames;
  addFingers(targetAt, targetNames, "mixamorig:", 0.8f);
  auto source = build(*sourceRoot, sourceAt, sourceNames);
  auto target = build(*targetRoot, targetAt, targetNames, 11);

  auto component = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = component.get();
  targetRoot->addComponent(component);
  retarget->setSource(PhRef<PhNode3d>(sourceRoot));
  world.loadNode();
  retarget->updateNodeContent();

  using B = PhHumanoidBone;
  // The index finger curls down at each joint, the thumb across the palm.
  for (Bone b :
       {B::LeftIndexProximal, B::LeftIndexIntermediate, B::LeftIndexDistal})
    turnInFrame(*sourceRoot, *source[b],
                Quat(Eigen::AngleAxisf(-0.6f, Vec3::UnitZ())));
  turnInFrame(*sourceRoot, *source[B::LeftThumbProximal],
              Quat(Eigen::AngleAxisf(0.7f, Vec3::UnitY())));
  retarget->updateNodeContent();

  for (auto [from, to] :
       {std::pair{B::LeftIndexProximal, B::LeftIndexIntermediate},
        std::pair{B::LeftIndexIntermediate, B::LeftIndexDistal},
        std::pair{B::LeftThumbMetacarpal, B::LeftThumbProximal},
        std::pair{B::LeftThumbProximal, B::LeftThumbDistal},
        std::pair{B::RightIndexProximal, B::RightIndexIntermediate}})
    EXPECT_LT(angle(bone(*targetRoot, target[from], target[to]),
                    bone(*sourceRoot, source[from], source[to])),
              1e-3f)
        << phHumanoidBoneName(from);
  world.unloadNode();
}

TEST(PhRetargetComponent3d, LongerArmsBendToBringTheHandsTogether) {
  PhNode3d world{"World"};
  PhNode3d *sourceRoot = world.createChild("Source");
  PhNode3d *targetRoot = world.createChild("Target");
  targetRoot->transform().setPosition(PhVector3f(3, 0, 0));
  auto source = build(*sourceRoot, standing(1.0f, 0.0f), kCmuNames);
  // The target's arms 1.4 times as long for the same body, in an A-pose.
  auto longArms = standing(1.0f, kPi / 4.0f);
  for (auto [upper, lower, hand] :
       {std::tuple{Bone::LeftUpperArm, Bone::LeftLowerArm, Bone::LeftHand},
        std::tuple{Bone::RightUpperArm, Bone::RightLowerArm,
                   Bone::RightHand}}) {
    const Vec3 shoulder = longArms[upper];
    for (Bone b : {lower, hand})
      longArms[b] = shoulder + 1.4f * (longArms[b] - shoulder);
  }
  auto target = build(*targetRoot, longArms, kMixamoNames, 9);
  const PhQuaternionf restArm =
      target[Bone::LeftUpperArm]->transform().rotation();

  auto component = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = component.get();
  targetRoot->addComponent(component);
  retarget->setSource(PhRef<PhNode3d>(sourceRoot));
  world.loadNode();
  retarget->updateNodeContent();

  const auto apart = [&] {
    return (inFrame(*targetRoot, *target[Bone::LeftHand]) -
            inFrame(*targetRoot, *target[Bone::RightHand]))
        .norm();
  };
  const auto straightness = [&](Bone upper, Bone lower, Bone hand) {
    return angle(bone(*targetRoot, target[upper], target[lower]),
                 bone(*targetRoot, target[lower], target[hand]));
  };

  // Held out in a T, the arms stay straight with or without reaching.
  retarget->setReachHands(1.0);
  retarget->updateNodeContent();
  EXPECT_NE(retarget->status().message.find("2 hands reaching"),
            std::string::npos)
      << retarget->status().message;
  EXPECT_LT(
      straightness(Bone::LeftUpperArm, Bone::LeftLowerArm, Bone::LeftHand),
      0.02f);
  EXPECT_LT(angle(bone(*targetRoot, target[Bone::LeftUpperArm],
                       target[Bone::LeftLowerArm]),
                  Vec3(1, 0, 0)),
            0.02f);

  // The source claps, its arms straight: its hands meet in front.
  const float inward = std::asin(0.15f / 0.55f);
  turnInFrame(*sourceRoot, *source[Bone::LeftUpperArm],
              Quat(Eigen::AngleAxisf(kPi / 2.0f + inward, Vec3::UnitY())));
  turnInFrame(*sourceRoot, *source[Bone::RightUpperArm],
              Quat(Eigen::AngleAxisf(-kPi / 2.0f - inward, Vec3::UnitY())));
  ASSERT_LT((inFrame(*sourceRoot, *source[Bone::LeftHand]) -
             inFrame(*sourceRoot, *source[Bone::RightHand]))
                .norm(),
            1e-4f);

  // Turning the bones alone, the longer arms cross over.
  retarget->setReachHands(0.0);
  retarget->updateNodeContent();
  EXPECT_GT(apart(), 0.1f);
  const Quat handTurn = rotationOf(target[Bone::LeftHand]->worldMatrix());

  // Reaching, the elbows bend and the hands meet, turned as they were.
  retarget->setReachHands(1.0);
  retarget->updateNodeContent();
  EXPECT_LT(apart(), 1e-3f);
  EXPECT_GT(
      straightness(Bone::LeftUpperArm, Bone::LeftLowerArm, Bone::LeftHand),
      0.3f);
  EXPECT_GT(
      std::abs(rotationOf(target[Bone::LeftHand]->worldMatrix()).dot(handTurn)),
      1.0f - 1e-5f);
  // The elbows bend down, each on its own side.
  for (auto [lower, x] : {std::pair{Bone::LeftLowerArm, 1.0f},
                          std::pair{Bone::RightLowerArm, -1.0f}}) {
    const Vec3 elbow = inFrame(*targetRoot, *target[lower]);
    EXPECT_LT(elbow.y(), 1.45f - 0.05f) << phHumanoidBoneName(lower);
    EXPECT_GT(elbow.x() * x, 0.0f) << phHumanoidBoneName(lower);
  }

  // Many steps on, still there: the layer reads the pose under it each step.
  for (int i = 0; i < 5; ++i) {
    retarget->peelPose();
    retarget->updateNodeContent();
  }
  EXPECT_LT(apart(), 1e-3f);

  // What is saved is the figure's own pose.
  ASSERT_NE(target[Bone::LeftUpperArm]->savedPose(), nullptr);
  EXPECT_TRUE(
      sameTurn(target[Bone::LeftUpperArm]->savedPose()->rotation(), restArm));
  world.unloadNode();
}

TEST(PhRetargetComponent3d, FollowsADevicesSkeleton) {
  PhNode3d world{"World"};
  PhNode3d *targetRoot = world.createChild("Target");
  auto target = build(*targetRoot, standing(1.0f, kPi / 4.0f), kMixamoNames, 4);
  auto device = std::make_shared<FakeMocap>();

  // The device's body, by VRM's names, in a T-pose at rest.
  const auto rest = standing(1.0f, 0.0f);
  auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
  std::map<Bone, int> index;
  for (const auto &[b, p] : rest) {
    Bone parent = phHumanoidParent(b);
    while (parent != Bone::Count && !index.contains(parent))
      parent = phHumanoidParent(parent);
    index[b] = static_cast<int>(joints->size());
    joints->push_back({std::string(phHumanoidBoneName(b)),
                       parent == Bone::Count ? -1 : index[parent],
                       PhVector3f(p), PhQuaternionf::Identity()});
  }
  // Its left arm down at the side: the arm and what hangs from it turned.
  const Quat down(Eigen::AngleAxisf(-kPi / 2.0f, Vec3::UnitZ()));
  const Vec3 shoulder = rest.at(Bone::LeftUpperArm);
  PhSkeletonFrame frame;
  frame.joints = joints;
  for (const auto &[b, p] : rest) {
    const bool arm = b == Bone::LeftUpperArm || b == Bone::LeftLowerArm ||
                     b == Bone::LeftHand;
    frame.positions.push_back(
        PhVector3f(arm ? Vec3(shoulder + down * (p - shoulder)) : p));
    frame.rotations.push_back(arm ? PhQuaternionf(down)
                                  : PhQuaternionf::Identity());
  }
  device->skeleton->publish(frame);

  auto component = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = component.get();
  targetRoot->addComponent(component);
  retarget->setDevice(PhRef<PhSensorSourceResource>(device));
  EXPECT_EQ(retarget->sensorOptions(), "Body");
  world.loadNode();
  retarget->updateNodeContent();
  EXPECT_NE(retarget->status().message.find("Following"), std::string::npos)
      << retarget->status().message;
  EXPECT_LT(angle(bone(*targetRoot, target[Bone::LeftUpperArm],
                       target[Bone::LeftLowerArm]),
                  Vec3(0, -1, 0)),
            1e-4f);
  // The other arm stays out in a T, as the body's is.
  EXPECT_LT(angle(bone(*targetRoot, target[Bone::RightUpperArm],
                       target[Bone::RightLowerArm]),
                  Vec3(-1, 0, 0)),
            1e-4f);
  world.unloadNode();
}

namespace {

// A device that measures points only (no turns), as the Body Tracker does: a
// T-pose skeleton by VRM's names, and frames of where each joint is and
// whether it was seen.
struct PointBody {
  std::shared_ptr<FakeMocap> device = std::make_shared<FakeMocap>();
  std::map<Bone, Vec3> rest = standing(1.0f, 0.0f);
  std::shared_ptr<std::vector<PhSkeletonJoint>> joints =
      std::make_shared<std::vector<PhSkeletonJoint>>();
  std::vector<Bone> order;

  PointBody() {
    std::map<Bone, int> index;
    for (const auto &[b, p] : rest) {
      Bone parent = phHumanoidParent(b);
      while (parent != Bone::Count && !index.contains(parent))
        parent = phHumanoidParent(parent);
      index[b] = static_cast<int>(joints->size());
      joints->push_back({std::string(phHumanoidBoneName(b)),
                         parent == Bone::Count ? -1 : index[parent],
                         PhVector3f(p), PhQuaternionf::Identity()});
      order.push_back(b);
    }
  }
  void publish(const std::map<Bone, Vec3> &at,
               std::initializer_list<Bone> lost = {}) {
    PhSkeletonFrame frame;
    frame.joints = joints;
    for (Bone b : order) {
      const bool seen = std::find(lost.begin(), lost.end(), b) == lost.end();
      frame.positions.push_back(
          PhVector3f(seen && at.contains(b) ? at.at(b) : rest.at(b)));
      frame.confidence.push_back(seen ? 1.0f : 0.0f);
    }
    device->skeleton->publish(frame);
  }
};

// The body with its left forearm turned up a quarter (the hand above the
// elbow).
std::map<Bone, Vec3> leftForearmUp(const std::map<Bone, Vec3> &rest) {
  std::map<Bone, Vec3> at = rest;
  const Vec3 elbow = rest.at(Bone::LeftLowerArm);
  at[Bone::LeftHand] =
      elbow + Vec3(0, (rest.at(Bone::LeftHand) - elbow).norm(), 0);
  return at;
}

struct Follower {
  PhNode3d world{"World"};
  PhNode3d *root = world.createChild("Target");
  std::map<Bone, PhNode3d *> nodes;
  PhRetargetComponent3d *retarget = nullptr;

  explicit Follower(PointBody &body, const std::map<Bone, Vec3> &at) {
    nodes = build(*root, at, kMixamoNames, 6);
    auto component = std::make_shared<PhRetargetComponent3d>();
    retarget = component.get();
    root->addComponent(component);
    retarget->setDevice(PhRef<PhSensorSourceResource>(body.device));
    world.loadNode();
  }
  ~Follower() { world.unloadNode(); }
  void step() {
    retarget->peelPose();
    retarget->updateNodeContent();
  }
  Vec3 direction(Bone from, Bone to) const {
    return bone(*root, nodes.at(from), nodes.at(to));
  }
};

void sleepFor(int ms) {
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

} // namespace

// A point the device loses does not snap its bone back: it stays where it was
// and eases back to the pose under; seen again for a moment only, it does not
// jerk back, and once seen for a while it eases in.
TEST(PhRetargetComponent3d, ALostBoneHoldsAndEasesBackRatherThanSnapping) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setLostFade(0.3);
  const PhQuaternionf authored =
      f.nodes[Bone::LeftLowerArm]->transform().rotation();
  const auto up = leftForearmUp(body.rest);
  body.publish(up);
  f.step();
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f);

  // The hand lost: the forearm cannot be aimed, and stays as it was.
  body.publish(up, {Bone::LeftHand});
  f.step();
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f);
  // After the fade, back to the pose under it.
  sleepFor(350);
  f.step();
  EXPECT_TRUE(
      sameTurn(f.nodes[Bone::LeftLowerArm]->transform().rotation(), authored));

  // Seen again for a moment: not yet.
  body.publish(up);
  f.step();
  EXPECT_TRUE(
      sameTurn(f.nodes[Bone::LeftLowerArm]->transform().rotation(), authored));
  // Seen for a while: it eases in, and then follows.
  sleepFor(120);
  f.step();
  sleepFor(200);
  f.step();
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f);
}

// With lostHold a lost bone stays where it was that long before going back.
TEST(PhRetargetComponent3d, ALostBoneStaysForLostHoldBeforeGoingBack) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setLostHold(0.3);
  f.retarget->setLostFade(0.1);
  const PhQuaternionf authored =
      f.nodes[Bone::LeftLowerArm]->transform().rotation();
  const auto up = leftForearmUp(body.rest);
  body.publish(up);
  f.step();
  body.publish(up, {Bone::LeftHand});
  f.step();
  sleepFor(150);
  f.step();
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f);
  sleepFor(350);
  f.step();
  EXPECT_TRUE(
      sameTurn(f.nodes[Bone::LeftLowerArm]->transform().rotation(), authored));
}

// No one seen and asked to hold: the figure keeps its last pose however long,
// and once someone is seen again a bone still lost goes back from there.
TEST(PhRetargetComponent3d, WithNoOneSeenHoldKeepsTheLastPose) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setWhenLost(PhRetargetWhenLost::Hold);
  f.retarget->setLostFade(0.1);
  const PhQuaternionf authored =
      f.nodes[Bone::LeftLowerArm]->transform().rotation();
  const auto up = leftForearmUp(body.rest);
  body.publish(up);
  f.step();

  PhSkeletonFrame nobody;
  nobody.joints = body.joints;
  for (Bone b : body.order) {
    nobody.positions.push_back(PhVector3f(body.rest.at(b)));
    nobody.confidence.push_back(0.0f);
  }
  body.device->skeleton->publish(nobody);
  f.step();
  sleepFor(300);
  f.step();
  EXPECT_NE(f.retarget->status().message.find("holding"), std::string::npos)
      << f.retarget->status().message;
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f);

  // A stray arm with no trunk (the tracker guessing after the person left)
  // is no one: everything still holds, that arm too.
  const PhQuaternionf heldRight =
      f.nodes[Bone::RightUpperArm]->transform().rotation();
  std::map<Bone, Vec3> stray = body.rest;
  stray[Bone::RightLowerArm] =
      body.rest.at(Bone::RightUpperArm) + Vec3(0, -0.3f, 0);
  {
    PhSkeletonFrame frame = nobody;
    for (size_t j = 0; j < body.order.size(); ++j) {
      const Bone b = body.order[j];
      if (b == Bone::RightUpperArm || b == Bone::RightLowerArm ||
          b == Bone::RightHand) {
        frame.positions[j] = PhVector3f(stray.at(b));
        frame.confidence[j] = 1.0f;
      }
    }
    body.device->skeleton->publish(frame);
  }
  f.step();
  sleepFor(300);
  f.step();
  EXPECT_NE(f.retarget->status().message.find("holding"), std::string::npos)
      << f.retarget->status().message;
  EXPECT_FALSE(f.retarget->isTracking());
  EXPECT_TRUE(sameTurn(f.nodes[Bone::RightUpperArm]->transform().rotation(),
                       heldRight));
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f);

  // Someone again, the left hand not seen: the forearm goes back from the
  // pose it was held in, not at once.
  body.publish(body.rest, {Bone::LeftHand});
  f.step();
  sleepFor(120);
  f.step();
  EXPECT_LT(
      angle(f.direction(Bone::LeftLowerArm, Bone::LeftHand), Vec3(0, 1, 0)),
      1e-3f)
      << f.retarget->status().message;
  sleepFor(200);
  f.step();
  EXPECT_TRUE(
      sameTurn(f.nodes[Bone::LeftLowerArm]->transform().rotation(), authored));

  // Returning instead, it goes back with no one seen.
  f.retarget->setWhenLost(PhRetargetWhenLost::Return);
  body.publish(up);
  f.step();
  sleepFor(120);
  f.step();
  sleepFor(200);
  f.step();
  body.device->skeleton->publish(nobody);
  f.step();
  sleepFor(200);
  f.step();
  EXPECT_TRUE(
      sameTurn(f.nodes[Bone::LeftLowerArm]->transform().rotation(), authored));
}

// `tracking` says whether anyone is followed, staying on for lostHold after
// the last bone is lost; a graph reads it by reflection.
TEST(PhRetargetComponent3d, TrackingSaysWhetherAnyoneIsSeen) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setLostHold(0.2);
  // The device moves it with the scene stopped, too.
  EXPECT_TRUE(f.retarget->hasLiveContent());
  const auto tracking = [&] {
    return f.retarget->typeInfo()
        ->getPropertyValue(f.retarget, "tracking")
        .toBool();
  };
  f.step();
  EXPECT_FALSE(tracking());
  body.publish(body.rest);
  f.step();
  EXPECT_TRUE(tracking());

  PhSkeletonFrame nobody;
  nobody.joints = body.joints;
  for (Bone b : body.order) {
    nobody.positions.push_back(PhVector3f(body.rest.at(b)));
    nobody.confidence.push_back(0.0f);
  }
  body.device->skeleton->publish(nobody);
  f.step();
  EXPECT_TRUE(tracking());
  sleepFor(250);
  f.step();
  EXPECT_FALSE(tracking());
}

// Knees not seen (someone at a desk): the hips stay at the height the figure
// has them (across the floor where the body is) and the legs keep the pose
// under; the trunk still leans as the body does.
TEST(PhRetargetComponent3d, WithNoKneeSeenTheHipsStayPut) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  const Vec3 hipsRootAt = inFrame(*f.root, *f.nodes[Bone::Hips]);
  const PhQuaternionf legAt =
      f.nodes[Bone::LeftUpperLeg]->transform().rotation();
  // The body lower (sitting) and leaning forward from the hips.
  std::map<Bone, Vec3> at = body.rest;
  const Vec3 hips = body.rest.at(Bone::Hips);
  const Quat lean(Eigen::AngleAxisf(-0.4f, Vec3::UnitX()));
  const auto isLeg = [](Bone b) {
    return b == Bone::LeftUpperLeg || b == Bone::LeftLowerLeg ||
           b == Bone::LeftFoot || b == Bone::LeftToes ||
           b == Bone::RightUpperLeg || b == Bone::RightLowerLeg ||
           b == Bone::RightFoot || b == Bone::RightToes;
  };
  for (auto &[b, p] : at) {
    p += Vec3(0.2f, -0.45f, 0);
    if (b != Bone::Hips && !isLeg(b))
      p = hips + Vec3(0.2f, -0.45f, 0) + lean * (body.rest.at(b) - hips);
  }
  body.publish(at, {Bone::LeftLowerLeg, Bone::RightLowerLeg, Bone::LeftFoot,
                    Bone::RightFoot, Bone::LeftToes, Bone::RightToes});
  f.step();
  EXPECT_NE(f.retarget->status().message.find("upper body only"),
            std::string::npos)
      << f.retarget->status().message;
  // Not sunk: across the floor where the body is, at the height it stood.
  EXPECT_LT(
      (inFrame(*f.root, *f.nodes[Bone::Hips]) - (hipsRootAt + Vec3(0.2f, 0, 0)))
          .norm(),
      1e-4f);
  EXPECT_TRUE(
      sameTurn(f.nodes[Bone::LeftUpperLeg]->transform().rotation(), legAt));
  EXPECT_LT(angle(f.direction(Bone::Spine, Bone::Chest), lean * Vec3(0, 1, 0)),
            1e-3f);

  // Told to follow the legs anyway, the hips go down as the body's went.
  f.retarget->setLowerBody(PhRetargetLowerBody::Follow);
  f.step();
  EXPECT_LT(inFrame(*f.root, *f.nodes[Bone::Hips]).y(), hipsRootAt.y() - 0.3f);
}

// Followed across the floor, then seen from the chest up only (sat down):
// the hips stay where they were put, not back to where the figure first
// stood, and go on across the floor as the neck does; with no one seen at all
// they go back.
TEST(PhRetargetComponent3d, LostHipsGoWhereTheNeckGoes) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setLostFade(0.1);
  const PhVector3f hipsAt = f.nodes[Bone::Hips]->transform().position();
  std::map<Bone, Vec3> moved = body.rest;
  for (auto &[b, p] : moved)
    p += Vec3(0.5f, 0, 0.3f);
  body.publish(moved);
  f.step();
  const PhVector3f placed = f.nodes[Bone::Hips]->transform().position();
  ASSERT_GT((placed - hipsAt).norm(), 0.4f);

  body.publish(moved, {Bone::Hips, Bone::LeftUpperLeg, Bone::RightUpperLeg,
                       Bone::LeftLowerLeg, Bone::RightLowerLeg, Bone::LeftFoot,
                       Bone::RightFoot, Bone::LeftToes, Bone::RightToes});
  f.step();
  sleepFor(200);
  f.step();
  EXPECT_TRUE(f.retarget->isTracking());
  EXPECT_LT((f.nodes[Bone::Hips]->transform().position() - placed).norm(),
            1e-5f)
      << f.retarget->status().message;

  // Moving on from the chest up, lower too (sitting): the hips go across the
  // floor as the neck does, at the height they were.
  const Vec3 placedAt = inFrame(*f.root, *f.nodes[Bone::Hips]);
  std::map<Bone, Vec3> shifted = moved;
  for (auto &[b, p] : shifted)
    p += Vec3(0.4f, -0.3f, 0);
  body.publish(shifted,
               {Bone::Hips, Bone::LeftUpperLeg, Bone::RightUpperLeg,
                Bone::LeftLowerLeg, Bone::RightLowerLeg, Bone::LeftFoot,
                Bone::RightFoot, Bone::LeftToes, Bone::RightToes});
  f.step();
  EXPECT_LT(
      (inFrame(*f.root, *f.nodes[Bone::Hips]) - (placedAt + Vec3(0.4f, 0, 0)))
          .norm(),
      1e-4f);

  PhSkeletonFrame nobody;
  nobody.joints = body.joints;
  for (Bone b : body.order) {
    nobody.positions.push_back(PhVector3f(body.rest.at(b)));
    nobody.confidence.push_back(0.0f);
  }
  body.device->skeleton->publish(nobody);
  f.step();
  EXPECT_GT((f.nodes[Bone::Hips]->transform().position() - hipsAt).norm(),
            0.4f);
  sleepFor(200);
  f.step();
  EXPECT_LT((f.nodes[Bone::Hips]->transform().position() - hipsAt).norm(),
            1e-5f);
}

// Never seen below the chest: the figure stands where the person is, by the
// neck, at its own height.
TEST(PhRetargetComponent3d, HipsNeverSeenArePlacedByTheNeck) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  const Vec3 hipsAt = inFrame(*f.root, *f.nodes[Bone::Hips]);
  std::map<Bone, Vec3> at = body.rest;
  for (auto &[b, p] : at)
    p += Vec3(-0.6f, -0.4f, 0.2f);
  body.publish(at, {Bone::Hips, Bone::LeftUpperLeg, Bone::RightUpperLeg,
                    Bone::LeftLowerLeg, Bone::RightLowerLeg, Bone::LeftFoot,
                    Bone::RightFoot, Bone::LeftToes, Bone::RightToes});
  f.step();
  EXPECT_LT(
      (inFrame(*f.root, *f.nodes[Bone::Hips]) - (hipsAt + Vec3(-0.6f, 0, 0.2f)))
          .norm(),
      1e-4f)
      << f.retarget->status().message;
}

// Asked to, the hips while not followed are as high as the pose under has
// them (a sitting animation under it): across the floor still by the neck.
TEST(PhRetargetComponent3d, UnseenHipsCanTakeTheirHeightFromThePoseUnder) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  body.publish(body.rest);
  f.step();
  const Vec3 standingAt = inFrame(*f.root, *f.nodes[Bone::Hips]);
  // The pose under sits: its hips 0.4 lower.
  PhNode3d *hips = f.nodes[Bone::Hips];
  f.retarget->peelPose();
  hips->transform().setPosition(hips->transform().position() +
                                PhVector3f(Vec3(hips->parent()
                                                    ->worldMatrix()
                                                    .toEigen()
                                                    .inverse()
                                                    .topLeftCorner<3, 3>() *
                                                Vec3(0, -0.4f, 0))));
  std::map<Bone, Vec3> at = body.rest;
  for (auto &[b, p] : at)
    p += Vec3(0.3f, -0.4f, 0);
  const std::initializer_list<Bone> legs = {
      Bone::Hips,         Bone::LeftUpperLeg,  Bone::RightUpperLeg,
      Bone::LeftLowerLeg, Bone::RightLowerLeg, Bone::LeftFoot,
      Bone::RightFoot,    Bone::LeftToes,      Bone::RightToes};
  body.publish(at, legs);
  f.retarget->updateNodeContent();
  // Held (the default): standing as it stood.
  EXPECT_LT((inFrame(*f.root, *hips) - (standingAt + Vec3(0.3f, 0, 0))).norm(),
            1e-4f);
  f.retarget->setUnseenHipsHeight(PhRetargetHipsHeight::PoseUnder);
  f.step();
  EXPECT_LT(
      (inFrame(*f.root, *hips) - (standingAt + Vec3(0.3f, -0.4f, 0))).norm(),
      1e-4f)
      << f.retarget->status().message;
}

namespace {
// The farthest a fitted figure's joint is from the point it was put on.
float farthestFrom(const Follower &f, const std::map<Bone, Vec3> &at,
                   std::initializer_list<Bone> lost = {}) {
  float farthest = 0.0f;
  for (Bone b :
       {Bone::Neck, Bone::LeftUpperArm, Bone::RightUpperArm, Bone::LeftLowerArm,
        Bone::RightLowerArm, Bone::LeftHand, Bone::RightHand,
        Bone::LeftUpperLeg, Bone::RightUpperLeg, Bone::LeftLowerLeg,
        Bone::RightLowerLeg, Bone::LeftFoot, Bone::RightFoot})
    if (std::find(lost.begin(), lost.end(), b) == lost.end())
      farthest = std::max(farthest,
                          (inFrame(*f.root, *f.nodes.at(b)) - at.at(b)).norm());
  return farthest;
}
} // namespace

// Fitting to points: a figure bigger than the person, made their size, has
// every joint on the point seen for it; left its size, it is not scaled.
TEST(PhRetargetComponent3d, PointsPutTheJointsOnWhatIsSeen) {
  PointBody body;
  Follower f(body, standing(1.15f, 0.0f));
  f.retarget->setFit(PhRetargetFit::Points);
  f.retarget->setMatchSize(true);
  f.retarget->setScaleTravel(false);
  body.publish(body.rest);
  f.step();
  std::map<Bone, Vec3> at = leftForearmUp(body.rest);
  for (auto &[b, p] : at)
    p += Vec3(0.3f, 0, 0.2f);
  body.publish(at);
  f.step();
  EXPECT_LT(farthestFrom(f, at), 0.01f) << f.retarget->status().message;
  EXPECT_NE(f.retarget->status().message.find("fitted to 13 points"),
            std::string::npos)
      << f.retarget->status().message;
  EXPECT_NEAR(f.nodes[Bone::Hips]->transform().scale().x(), 1.0f / 1.15f,
              1e-3f);

  f.retarget->setMatchSize(false);
  f.step();
  EXPECT_NEAR(f.nodes[Bone::Hips]->transform().scale().x(), 1.0f, 1e-6f);
  EXPECT_GT(farthestFrom(f, at), 0.02f) << "too big to be on them all";
}

// A figure smaller than the person, let to stretch its bones, puts its
// joints on all the points; not let to, it falls short.
TEST(PhRetargetComponent3d, PointsStretchTheBonesOntoWhatTurningCannotReach) {
  PointBody body;
  Follower f(body, standing(0.9f, 0.0f));
  f.retarget->setFit(PhRetargetFit::Points);
  f.retarget->setScaleTravel(false);
  std::map<Bone, Vec3> at = leftForearmUp(body.rest);
  body.publish(at);
  f.step();
  EXPECT_GT(farthestFrom(f, at), 0.02f) << f.retarget->status().message;
  f.retarget->setMaxStretch(1.3);
  f.step();
  EXPECT_LT(farthestFrom(f, at), 0.01f) << f.retarget->status().message;
}

// A point at a wrong depth (a wrist read off the wall behind): farther from
// the elbow than a forearm reaches, it is left out and the rest still fit.
TEST(PhRetargetComponent3d, PointsLeaveOutAPointNoBoneReaches) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setFit(PhRetargetFit::Points);
  f.retarget->setScaleTravel(false);
  body.publish(body.rest);
  f.step();
  std::map<Bone, Vec3> at = body.rest;
  at[Bone::LeftHand] += Vec3(0, 0, 0.8f);
  body.publish(at);
  f.step();
  EXPECT_NE(f.retarget->status().message.find("1 left out"), std::string::npos)
      << f.retarget->status().message;
  EXPECT_LT(farthestFrom(f, at, {Bone::LeftHand}), 0.01f)
      << f.retarget->status().message;
  EXPECT_GT(
      (inFrame(*f.root, *f.nodes[Bone::LeftHand]) - at[Bone::LeftHand]).norm(),
      0.5f)
      << "not pulled towards the wall";
}

// The size by what fits: the tracker's lengths say the person is as big as
// the figure, the points say smaller; the figure takes the points' size.
TEST(PhRetargetComponent3d, MatchSizeFindsTheSizeThePointsFit) {
  PointBody body; // its rest: as big as the figure
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setFit(PhRetargetFit::Points);
  f.retarget->setMatchSize(true);
  f.retarget->setScaleTravel(false);
  const std::map<Bone, Vec3> smaller = standing(0.85f, 0.0f);
  for (int i = 0; i < 8; ++i) {
    body.publish(smaller);
    f.step();
    sleepFor(260);
  }
  body.publish(smaller);
  f.step();
  EXPECT_NEAR(f.nodes[Bone::Hips]->transform().scale().x(), 0.85f, 0.04f)
      << f.retarget->status().message;
  EXPECT_LT(farthestFrom(f, smaller), 0.03f) << f.retarget->status().message;
}

// The legs not seen, lower (crouched): the neck and arms on their points,
// the feet planted on the floor where they stood, the knees bent.
TEST(PhRetargetComponent3d, PointsWithTheLegsUnseenPlantTheFeet) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  f.retarget->setFit(PhRetargetFit::Points);
  f.retarget->setScaleTravel(false);
  body.publish(body.rest);
  f.step();
  const Vec3 footAt = inFrame(*f.root, *f.nodes[Bone::LeftFoot]);
  std::map<Bone, Vec3> at = body.rest;
  for (auto &[b, p] : at)
    p += Vec3(0, -0.15f, 0);
  const std::initializer_list<Bone> legs = {
      Bone::Hips,         Bone::LeftUpperLeg,  Bone::RightUpperLeg,
      Bone::LeftLowerLeg, Bone::RightLowerLeg, Bone::LeftFoot,
      Bone::RightFoot,    Bone::LeftToes,      Bone::RightToes};
  body.publish(at, legs);
  f.step();
  f.step();
  EXPECT_LT(farthestFrom(f, at, legs), 0.01f) << f.retarget->status().message;
  EXPECT_LT((inFrame(*f.root, *f.nodes[Bone::LeftFoot]) - footAt).norm(), 0.01f)
      << "planted where it stood";
  // Bent: the knee in front of the line from the hip to the ankle.
  const Vec3 hip = inFrame(*f.root, *f.nodes[Bone::LeftUpperLeg]);
  const Vec3 knee = inFrame(*f.root, *f.nodes[Bone::LeftLowerLeg]);
  const Vec3 ankle = inFrame(*f.root, *f.nodes[Bone::LeftFoot]);
  EXPECT_LT((ankle - hip).norm(),
            (knee - hip).norm() + (ankle - knee).norm() - 0.01f);
  // Upright: the hips under the neck, not forward under a trunk leaning back.
  const Vec3 hips = inFrame(*f.root, *f.nodes[Bone::Hips]);
  const Vec3 neck = inFrame(*f.root, *f.nodes[Bone::Neck]);
  EXPECT_LT(Eigen::Vector2f(hips.x() - neck.x(), hips.z() - neck.z()).norm(),
            0.01f);
}

// From the chest up: the hips and the trunk's own points out of view, the
// trunk still turns as the shoulders do (the hips staying where they are).
TEST(PhRetargetComponent3d, WithTheHipsOutOfViewTheTrunkTurnsWithTheShoulders) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  const PhVector3f hipsAt = f.nodes[Bone::Hips]->transform().position();
  const Vec3 neck = body.rest.at(Bone::Neck);
  const Quat turn(Eigen::AngleAxisf(0.5f, Vec3::UnitY()));
  std::map<Bone, Vec3> at = body.rest;
  for (auto &[b, p] : at)
    p = neck + turn * (p - neck);
  body.publish(at, {Bone::Hips, Bone::Spine, Bone::Chest, Bone::UpperChest,
                    Bone::LeftUpperLeg, Bone::RightUpperLeg, Bone::LeftLowerLeg,
                    Bone::RightLowerLeg, Bone::LeftFoot, Bone::RightFoot,
                    Bone::LeftToes, Bone::RightToes});
  f.step();
  EXPECT_LT((f.nodes[Bone::Hips]->transform().position() - hipsAt).norm(),
            1e-6f);
  const Vec3 across =
      (body.rest.at(Bone::LeftUpperArm) - body.rest.at(Bone::RightUpperArm))
          .normalized();
  EXPECT_LT(angle(f.direction(Bone::RightUpperArm, Bone::LeftUpperArm),
                  turn * across),
            1e-3f)
      << f.retarget->status().message;
}

// A head point far off (guessed above the frame): the neck turns towards it
// only as far as a neck turns, and the head no further than a head.
TEST(PhRetargetComponent3d, TheNeckAndHeadTurnOnlyAsFarAsAPersons) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  const PhQuaternionf neckAt = f.nodes[Bone::Neck]->transform().rotation();
  std::map<Bone, Vec3> at = body.rest;
  at[Bone::Head] = at[Bone::Neck] + Vec3(0.3f, 0.01f, 0);
  body.publish(at);
  f.step();
  const float turned =
      Eigen::AngleAxisf(neckAt.toEigen().inverse() *
                        f.nodes[Bone::Neck]->transform().rotation().toEigen())
          .angle();
  EXPECT_GT(turned, 0.5f) << "it does turn";
  EXPECT_LT(turned, 0.71f) << "but not past 40 degrees";
}

// An elbow lost with its hand seen: the arm bends to put the hand there.
TEST(PhRetargetComponent3d, ALostElbowBendsToTheHandItCanSee) {
  PointBody body;
  Follower f(body, standing(1.0f, 0.0f));
  // The forearm up, then the elbow out of view.
  const auto up = leftForearmUp(body.rest);
  body.publish(up, {Bone::LeftLowerArm});
  f.step();
  EXPECT_NE(f.retarget->status().message.find("1 hand reaching"),
            std::string::npos)
      << f.retarget->status().message;
  EXPECT_LT((inFrame(*f.root, *f.nodes[Bone::LeftHand]) - up.at(Bone::LeftHand))
                .norm(),
            2e-3f);
}

// ── Recording ──────────────────────────────────────────────────────────────

TEST(PhMotionRecorderComponent3d, WritesABvhThatComesBackAsTheSameMotion) {
  PhNode3d world{"World"};
  PhNode3d *figure = world.createChild("Figure");
  auto nodes = build(*figure, standing(1.0f, kPi / 5.0f), kCmuNames, 21);
  // A mesh at the figure's top is not part of its skeleton.
  figure->createChild("Body")->addComponent(
      std::make_shared<PhMeshComponent3d>());
  auto component = std::make_shared<PhMotionRecorderComponent3d>();
  PhMotionRecorderComponent3d *recorder = component.get();
  figure->addComponent(component);
  const auto path = scratch("Take.bvh");
  recorder->setPath(PhFilePath::toUtf8(path));
  world.loadNode();

  turnInFrame(*figure, *nodes[Bone::LeftUpperArm],
              Quat(Eigen::AngleAxisf(1.1f, Vec3(0.3f, 1, 0.2f).normalized())));
  turnInFrame(*figure, *nodes[Bone::RightLowerLeg],
              Quat(Eigen::AngleAxisf(-0.7f, Vec3::UnitX())));
  nodes[Bone::Hips]->transform().setPosition(PhVector3f(0.2f, 0.9f, -0.3f));
  std::map<std::string, Vec3> expected;
  for (const auto &[b, node] : nodes)
    expected[node->name()] = inFrame(*figure, *node);

  recorder->setRecording(true);
  recorder->lateUpdateContent();
  EXPECT_EQ(recorder->frameCount(), 1);
  recorder->setRecording(false);
  ASSERT_TRUE(std::filesystem::exists(path)) << recorder->status().message;

  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(PhFilePath::toUtf8(path)));
  std::unique_ptr<PhNode3d> back(
      PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(back, nullptr);
  EXPECT_EQ(back->findByPath("Body"), nullptr);
  // At rest it stands as the figure stood when saved.
  PhNode3d *backArm = nullptr;
  std::function<void(PhNode3d &)> find = [&](PhNode3d &n) {
    if (n.name() == "LeftArm")
      backArm = &n;
    for (auto *c : n.children())
      find(*c);
  };
  find(*back);
  ASSERT_NE(backArm, nullptr);
  EXPECT_LT((inFrame(*back, *backArm) -
             standing(1.0f, kPi / 5.0f).at(Bone::LeftUpperArm))
                .norm(),
            1e-5f);

  PhAnimationPlayer player;
  player.setMix(container->animations()[0].clip->clip());
  player.setTime(0.0);
  player.evaluate(
      [&](const std::string &p) -> PhObject * { return back->findByPath(p); });
  std::function<void(PhNode3d &)> check = [&](PhNode3d &n) {
    if (expected.contains(n.name()))
      EXPECT_LT((inFrame(*back, n) - expected[n.name()]).norm(), 1e-4f)
          << n.name();
    for (auto *c : n.children())
      check(*c);
  };
  check(*back);
  world.unloadNode();
}

// A character from a tool, as it comes: set PHANTOM_SKINNED_FBX to a Mixamo
// download. Its take, retargeted to a figure built differently, points every
// limb the same way; recorded, it comes back from the BVH as itself.
TEST(PhRetargetComponent3d, AnFbxTakeRetargetsAndRecords) {
  const char *path = std::getenv("PHANTOM_SKINNED_FBX");
  if (!path || !*path)
    GTEST_SKIP() << "PHANTOM_SKINNED_FBX is not set";
  auto container = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(container->loadFromFile(path));
  ASSERT_FALSE(container->animations().empty());
  PhNode3d world{"World"};
  PhNode3d *character =
      world.addChild(PhScene3dArchive::instantiateContainer(*container));
  ASSERT_NE(character, nullptr);

  // A CMU-named stick figure where the character's bones are at rest, at half
  // the size and with no turned joints.
  PhHumanoidMap3d map;
  const PhHumanoidFigure3d sourceFigure = map.resolve(*character);
  const PhHumanoidNodes3d &sourceNodes = sourceFigure.nodes;
  const PhHumanoidPose rest = phHumanoidPoseOf(*character, sourceFigure);
  std::map<Bone, Vec3> at;
  for (const auto &[b, name] : kCmuNames)
    if (rest.has(b))
      at[b] = 0.5f * rest[b].rest.position.toEigen().cast<float>();
  ASSERT_GE(at.size(), 20u);
  PhNode3d *figure = world.createChild("Figure");
  figure->transform().setPosition(PhVector3f(2, 0, 0));
  auto target = build(*figure, at, kCmuNames);

  auto retargetComponent = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = retargetComponent.get();
  figure->addComponent(retargetComponent);
  retarget->setSource(PhRef<PhNode3d>(character));
  auto recorderComponent = std::make_shared<PhMotionRecorderComponent3d>();
  PhMotionRecorderComponent3d *recorder = recorderComponent.get();
  character->addComponent(recorderComponent);
  const auto bvh = scratch("Dance.bvh");
  recorder->setPath(PhFilePath::toUtf8(bvh));
  world.loadNode();

  // Taken up at rest, as in the editor before playing.
  retarget->updateNodeContent();
  recorder->updateNodeContent();

  PhAnimationPlayer player;
  player.setMix(container->animations()[0].clip->clip());
  const auto findNode = [&](const std::string &p) -> PhObject * {
    return character->findByPath(p);
  };
  const auto source = [&](Bone b) {
    return sourceNodes[static_cast<size_t>(b)];
  };
  std::map<std::string, Vec3> recorded;
  recorder->setRecording(true);
  for (double time : {0.0, 1.3, 2.9, 4.4, 6.1}) {
    player.setTime(time);
    player.evaluate(findNode);
    retarget->updateNodeContent();
    for (auto [from, to] : {std::pair{Bone::LeftUpperArm, Bone::LeftLowerArm},
                            std::pair{Bone::LeftLowerArm, Bone::LeftHand},
                            std::pair{Bone::RightUpperArm, Bone::RightLowerArm},
                            std::pair{Bone::RightLowerArm, Bone::RightHand},
                            std::pair{Bone::LeftUpperLeg, Bone::LeftLowerLeg},
                            std::pair{Bone::RightLowerLeg, Bone::RightFoot},
                            std::pair{Bone::Spine, Bone::Chest}})
      EXPECT_LT(angle(bone(*figure, target[from], target[to]),
                      bone(*character, source(from), source(to))),
                1e-3f)
          << phHumanoidBoneName(from) << " at " << time << " s";
    if (time == 0.0) {
      recorder->lateUpdateContent();
      for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
        if (sourceNodes[b])
          recorded[sourceNodes[b]->name()] =
              inFrame(*character, *sourceNodes[b]);
    }
  }
  recorder->setRecording(false);
  ASSERT_TRUE(std::filesystem::exists(bvh)) << recorder->status().message;

  auto take = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(take->loadFromFile(PhFilePath::toUtf8(bvh)));
  std::unique_ptr<PhNode3d> back(PhScene3dArchive::instantiateContainer(*take));
  ASSERT_NE(back, nullptr);
  PhAnimationPlayer replay;
  replay.setMix(take->animations()[0].clip->clip());
  replay.setTime(0.0);
  replay.evaluate(
      [&](const std::string &p) -> PhObject * { return back->findByPath(p); });
  size_t checked = 0;
  std::function<void(PhNode3d &)> check = [&](PhNode3d &n) {
    if (recorded.contains(n.name())) {
      EXPECT_LT((inFrame(*back, n) - recorded[n.name()]).norm(), 1e-3f)
          << n.name();
      ++checked;
    }
    for (auto *c : n.children())
      check(*c);
  };
  check(*back);
  EXPECT_GE(checked, 20u);

  // Built in the character's proportions, its hands already reach where the
  // character's do: reaching for them changes nothing.
  retarget->setReachHands(1.0);
  for (double time : {0.7, 2.2, 3.6, 5.3}) {
    player.setTime(time);
    player.evaluate(findNode);
    retarget->updateNodeContent();
    EXPECT_NE(retarget->status().message.find("2 hands reaching"),
              std::string::npos);
    for (Bone hand : {Bone::LeftHand, Bone::RightHand}) {
      const Vec3 middle =
          0.5f * (inFrame(*character, *source(Bone::LeftUpperArm)) +
                  inFrame(*character, *source(Bone::RightUpperArm)));
      const Vec3 targetMiddle =
          0.5f * (inFrame(*figure, *target[Bone::LeftUpperArm]) +
                  inFrame(*figure, *target[Bone::RightUpperArm]));
      EXPECT_LT((inFrame(*figure, *target[hand]) - targetMiddle -
                 0.5f * (inFrame(*character, *source(hand)) - middle))
                    .norm(),
                1e-3f)
          << phHumanoidBoneName(hand) << " at " << time << " s";
    }
  }
  world.unloadNode();
}

// Retarget and foot placement on one figure, following a device that tracks
// points and loses them -- no one in view, legs out of sight, arms only --
// through the scene's content pass: at every step what would be saved of each
// bone is the figure's own pose, never the motion over it.
TEST(PhRetargetComponent3d, UnderFootPlacementSavesTheFiguresOwnPose) {
  PhScene3d scene;
  PhNode3d *world = scene.rootNode();
  PhNode3d *targetRoot = world->createChild("Character");
  auto target = build(*targetRoot, standing(1.0f, kPi / 4.0f), kMixamoNames, 4);
  PhNode3d *floorNode = world->createChild("Floor");
  auto floorMesh = std::make_shared<PhMeshComponent3d>();
  floorMesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makeBoxGeometry(6, 0.2f, 6))));
  floorNode->addComponent(floorMesh);
  floorNode->transform().setPosition(PhVector3f(0, -0.15f, 0));

  auto device = std::make_shared<FakeMocap>();
  const auto rest = standing(1.0f, 0.0f);
  auto joints = std::make_shared<std::vector<PhSkeletonJoint>>();
  std::map<Bone, int> index;
  std::vector<Bone> order;
  for (const auto &[b, p] : rest) {
    Bone parent = phHumanoidParent(b);
    while (parent != Bone::Count && !index.contains(parent))
      parent = phHumanoidParent(parent);
    index[b] = static_cast<int>(joints->size());
    order.push_back(b);
    joints->push_back({std::string(phHumanoidBoneName(b)),
                       parent == Bone::Count ? -1 : index[parent],
                       PhVector3f(p), PhQuaternionf::Identity()});
  }

  auto retargetComponent = std::make_shared<PhRetargetComponent3d>();
  PhRetargetComponent3d *retarget = retargetComponent.get();
  targetRoot->addComponent(retargetComponent);
  retarget->setDevice(PhRef<PhSensorSourceResource>(device));
  retarget->setScaleTravel(false);
  auto feetComponent = std::make_shared<PhFootPlacementComponent3d>();
  PhFootPlacementComponent3d *feet = feetComponent.get();
  targetRoot->addComponent(feetComponent);
  feet->setSmoothing(0.0);

  std::map<PhNode3d *, PhTransformf> authored;
  for (const auto &[b, node] : target)
    authored[node] = node->transform();
  world->loadNode();

  const auto isLeg = [](Bone b) {
    return b == Bone::LeftUpperLeg || b == Bone::LeftLowerLeg ||
           b == Bone::LeftFoot || b == Bone::LeftToes ||
           b == Bone::RightUpperLeg || b == Bone::RightLowerLeg ||
           b == Bone::RightFoot || b == Bone::RightToes;
  };
  const auto isArm = [](Bone b) {
    const auto i = static_cast<size_t>(b);
    return i >= static_cast<size_t>(Bone::LeftShoulder) &&
           i <= static_cast<size_t>(Bone::RightHand);
  };
  std::mt19937 random(7);
  std::uniform_real_distribution<float> jitter(-0.15f, 0.15f);
  for (int step = 0; step < 40; ++step) {
    // All tracked, no one in view, legs lost (sitting), arms only.
    const int phase = (step / 3) % 4;
    PhSkeletonFrame frame;
    frame.joints = joints;
    const Vec3 sway(jitter(random), 0.5f * jitter(random), jitter(random));
    for (Bone b : order) {
      Vec3 p = rest.at(b);
      if (isArm(b))
        p += Vec3(0, jitter(random), jitter(random));
      frame.positions.push_back(PhVector3f(Vec3(p + sway)));
      const bool seen =
          phase == 0 || (phase == 2 && !isLeg(b)) || (phase == 3 && isArm(b));
      frame.confidence.push_back(seen ? 1.0f : 0.0f);
    }
    // Now and then the device measures the body again: a new skeleton.
    if (step % 7 == 6) {
      auto remeasured = std::make_shared<std::vector<PhSkeletonJoint>>(*joints);
      for (auto &joint : *remeasured)
        joint.restPosition = PhVector3f(
            Vec3(joint.restPosition.toEigen() * (1.0f + 0.02f * phase)));
      joints = remeasured;
      frame.joints = joints;
    }
    // And now and then it has no skeleton at all (the retarget lets go), or
    // foot placement is turned down to nothing.
    if (step % 11 == 5)
      frame.joints = nullptr;
    feet->setWeight(step % 13 == 8 ? 0.0 : 1.0);
    device->skeleton->publish(frame);
    // The device is slower than the scene: each frame shows for three steps.
    for (int repeat = 0; repeat < 3; ++repeat)
      scene.updateContent();

    for (const auto &[node, pose] : authored) {
      const PhTransformf saved =
          node->savedPose() ? *node->savedPose() : node->transform();
      EXPECT_LT((saved.position().toEigen() - pose.position().toEigen()).norm(),
                1e-5f)
          << node->name() << " position at step " << step << " (phase " << phase
          << "): " << retarget->status().message;
      EXPECT_TRUE(sameTurn(saved.rotation(), pose.rotation()))
          << node->name() << " rotation at step " << step << " (phase " << phase
          << "): " << retarget->status().message;
    }
  }
  world->unloadNode();
}
