#include "kinematics/PhHumanoid.hpp"

#include <map>
#include <numbers>
#include <random>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Bone = PhHumanoidBone;
using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

constexpr double kPi = std::numbers::pi;

// A rig to recognise: names in the order given, each with its parent's name.
struct Rig {
  std::vector<PhHumanoidJointName> joints;
  std::map<std::string, int> index;

  Rig &add(const std::string &name, const std::string &parent = {}) {
    index[name] = static_cast<int>(joints.size());
    joints.push_back({name, parent.empty() ? -1 : index.at(parent)});
    return *this;
  }
  // A chain, each under the one before, the first under `parent`.
  Rig &chain(const std::string &parent, std::vector<std::string> names) {
    std::string at = parent;
    for (const auto &name : names) {
      add(name, at);
      at = name;
    }
    return *this;
  }
  std::string nameOf(int joint) const {
    return joint < 0 ? "(none)" : joints[joint].name;
  }
};

void expectBones(const Rig &rig,
                 const std::vector<std::pair<Bone, std::string>> &expected) {
  const auto found = phGuessHumanoidBones(rig.joints);
  for (const auto &[bone, name] : expected)
    EXPECT_EQ(rig.nameOf(found[static_cast<size_t>(bone)]), name)
        << phHumanoidBoneName(bone);
}

Rig mixamo() {
  Rig r;
  r.add("mixamorig:Hips");
  r.chain("mixamorig:Hips",
          {"mixamorig:Spine", "mixamorig:Spine1", "mixamorig:Spine2",
           "mixamorig:Neck", "mixamorig:Head", "mixamorig:HeadTop_End"});
  for (std::string side : {"Left", "Right"}) {
    const std::string p = "mixamorig:" + side;
    r.chain("mixamorig:Spine2",
            {p + "Shoulder", p + "Arm", p + "ForeArm", p + "Hand"});
    r.chain(p + "Hand", {p + "HandThumb1", p + "HandThumb2", p + "HandThumb3",
                         p + "HandThumb4"});
    r.chain(p + "Hand", {p + "HandIndex1", p + "HandIndex2", p + "HandIndex3",
                         p + "HandIndex4"});
    r.chain("mixamorig:Hips",
            {p + "UpLeg", p + "Leg", p + "Foot", p + "ToeBase", p + "Toe_End"});
  }
  return r;
}

} // namespace

// VRM 0.x and VMC name the thumb one bone out: an avatar whose thumbs came in
// shifted curls them from the wrong joint.
TEST(PhHumanoidBone, NamesUnitysBonesAsVrm1Does) {
  EXPECT_EQ(phHumanoidBoneFromUnityName("LeftUpperArm"), Bone::LeftUpperArm);
  EXPECT_EQ(phHumanoidBoneFromUnityName("LeftThumbProximal"),
            Bone::LeftThumbMetacarpal);
  EXPECT_EQ(phHumanoidBoneFromUnityName("rightThumbIntermediate"),
            Bone::RightThumbProximal);
  EXPECT_EQ(phHumanoidBoneFromUnityName("RightThumbDistal"),
            Bone::RightThumbDistal);
  EXPECT_EQ(phHumanoidBoneFromUnityName("upperChest"), Bone::UpperChest);
  EXPECT_FALSE(phHumanoidBoneFromUnityName("leftThumbMetacarpal"));
  EXPECT_FALSE(phHumanoidBoneFromUnityName("LastBone"));
}

TEST(PhHumanoidBone, NamesAreVrmsBothWays) {
  EXPECT_EQ(phHumanoidBoneName(Bone::LeftUpperArm), "leftUpperArm");
  EXPECT_EQ(phHumanoidBoneFromName("LEFTUPPERARM"), Bone::LeftUpperArm);
  EXPECT_EQ(phHumanoidBoneFromName("rightLittleDistal"),
            Bone::RightLittleDistal);
  EXPECT_FALSE(phHumanoidBoneFromName("tail").has_value());
  EXPECT_EQ(phHumanoidParent(Bone::Hips), Bone::Count);
  EXPECT_EQ(phHumanoidParent(Bone::Neck), Bone::UpperChest);
  EXPECT_EQ(phHumanoidParent(Bone::RightHand), Bone::RightLowerArm);
  EXPECT_EQ(phHumanoidParent(Bone::RightIndexProximal), Bone::RightHand);
  EXPECT_EQ(phHumanoidParent(Bone::LeftThumbDistal), Bone::LeftThumbProximal);
  EXPECT_EQ(phHumanoidParent(Bone::LeftToes), Bone::LeftFoot);
}

TEST(PhHumanoidGuess, Mixamo) {
  const auto found = phGuessHumanoidBones(mixamo().joints);
  expectBones(mixamo(),
              {{Bone::Hips, "mixamorig:Hips"},
               {Bone::Spine, "mixamorig:Spine"},
               {Bone::Chest, "mixamorig:Spine1"},
               {Bone::UpperChest, "mixamorig:Spine2"},
               {Bone::Neck, "mixamorig:Neck"},
               {Bone::Head, "mixamorig:Head"},
               {Bone::LeftShoulder, "mixamorig:LeftShoulder"},
               {Bone::LeftUpperArm, "mixamorig:LeftArm"},
               {Bone::LeftLowerArm, "mixamorig:LeftForeArm"},
               {Bone::LeftHand, "mixamorig:LeftHand"},
               {Bone::LeftThumbMetacarpal, "mixamorig:LeftHandThumb1"},
               {Bone::LeftThumbDistal, "mixamorig:LeftHandThumb3"},
               {Bone::LeftIndexProximal, "mixamorig:LeftHandIndex1"},
               {Bone::LeftIndexDistal, "mixamorig:LeftHandIndex3"},
               {Bone::RightUpperLeg, "mixamorig:RightUpLeg"},
               {Bone::RightLowerLeg, "mixamorig:RightLeg"},
               {Bone::RightFoot, "mixamorig:RightFoot"},
               {Bone::RightToes, "mixamorig:RightToeBase"},
               {Bone::LeftEye, "(none)"},
               {Bone::LeftMiddleProximal, "(none)"}});
  (void)found;
}

TEST(PhHumanoidGuess, CmuBvh) {
  Rig r;
  r.add("Hips");
  r.chain("Hips", {"LowerBack", "Spine", "Spine1", "Neck", "Neck1", "Head"});
  for (std::string side : {"Left", "Right"}) {
    const std::string s = side.substr(0, 1);
    r.chain("Hips", {s + "HipJoint", side + "UpLeg", side + "Leg",
                     side + "Foot", side + "ToeBase"});
    r.chain("Spine1",
            {side + "Shoulder", side + "Arm", side + "ForeArm", side + "Hand",
             side + "FingerBase", side + "HandIndex1"});
    r.add(s + "Thumb", side + "Hand");
  }
  expectBones(r, {{Bone::Hips, "Hips"},
                  {Bone::Spine, "LowerBack"},
                  {Bone::Chest, "Spine"},
                  {Bone::UpperChest, "Spine1"},
                  {Bone::Neck, "Neck"},
                  {Bone::Head, "Head"},
                  {Bone::LeftUpperLeg, "LeftUpLeg"},
                  {Bone::LeftLowerLeg, "LeftLeg"},
                  {Bone::RightShoulder, "RightShoulder"},
                  {Bone::RightUpperArm, "RightArm"},
                  {Bone::RightHand, "RightHand"},
                  {Bone::LeftThumbMetacarpal, "LThumb"},
                  {Bone::LeftIndexProximal, "LeftHandIndex1"}});
}

TEST(PhHumanoidGuess, VRoid) {
  Rig r;
  r.add("Root").add("J_Bip_C_Hips", "Root");
  r.chain("J_Bip_C_Hips",
          {"J_Bip_C_Spine", "J_Bip_C_Chest", "J_Bip_C_UpperChest",
           "J_Bip_C_Neck", "J_Bip_C_Head", "J_Adj_L_FaceEye"});
  r.add("J_Sec_Hair1_01", "J_Bip_C_Head");
  r.add("J_Sec_L_Bust1", "J_Bip_C_UpperChest");
  for (std::string s : {"L", "R"}) {
    const std::string p = "J_Bip_" + s + "_";
    r.chain("J_Bip_C_UpperChest",
            {p + "Shoulder", p + "UpperArm", p + "LowerArm", p + "Hand"});
    r.chain(p + "Hand", {p + "Thumb1", p + "Thumb2", p + "Thumb3"});
    r.chain(p + "Hand", {p + "Little1", p + "Little2", p + "Little3"});
    r.chain("J_Bip_C_Hips",
            {p + "UpperLeg", p + "LowerLeg", p + "Foot", p + "ToeBase"});
  }
  expectBones(r, {{Bone::Hips, "J_Bip_C_Hips"},
                  {Bone::Spine, "J_Bip_C_Spine"},
                  {Bone::Chest, "J_Bip_C_Chest"},
                  {Bone::UpperChest, "J_Bip_C_UpperChest"},
                  {Bone::Head, "J_Bip_C_Head"},
                  {Bone::LeftEye, "J_Adj_L_FaceEye"},
                  {Bone::RightLowerArm, "J_Bip_R_LowerArm"},
                  {Bone::RightThumbProximal, "J_Bip_R_Thumb2"},
                  {Bone::LeftLittleDistal, "J_Bip_L_Little3"},
                  {Bone::LeftToes, "J_Bip_L_ToeBase"}});
}

TEST(PhHumanoidGuess, UnrealMannequinLeavesTwistsAndExtraSpinesOut) {
  Rig r;
  r.add("root").add("pelvis", "root");
  r.chain("pelvis", {"spine_01", "spine_02", "spine_03", "spine_04", "spine_05",
                     "neck_01", "neck_02", "head"});
  r.add("ik_hand_root", "root");
  r.add("ik_hand_l", "ik_hand_root");
  for (std::string s : {"l", "r"}) {
    r.chain("spine_05",
            {"clavicle_" + s, "upperarm_" + s, "lowerarm_" + s, "hand_" + s});
    r.add("upperarm_twist_01_" + s, "upperarm_" + s);
    r.add("thumb_01_" + s, "hand_" + s);
    r.chain("hand_" + s, {"index_metacarpal_" + s, "index_01_" + s});
    r.chain("pelvis", {"thigh_" + s, "calf_" + s, "foot_" + s, "ball_" + s});
    r.add("calf_twist_01_" + s, "calf_" + s);
  }
  expectBones(r, {{Bone::Hips, "pelvis"},
                  {Bone::Spine, "spine_01"},
                  {Bone::Chest, "spine_02"},
                  {Bone::UpperChest, "spine_05"},
                  {Bone::Neck, "neck_01"},
                  {Bone::LeftShoulder, "clavicle_l"},
                  {Bone::LeftUpperArm, "upperarm_l"},
                  {Bone::LeftHand, "hand_l"},
                  {Bone::LeftThumbMetacarpal, "thumb_01_l"},
                  {Bone::LeftIndexProximal, "index_01_l"},
                  {Bone::RightLowerLeg, "calf_r"},
                  {Bone::RightToes, "ball_r"}});
}

TEST(PhHumanoidGuess, ABoneIsOnlyTakenBelowTheBoneItHangsFrom) {
  Rig r = mixamo();
  // A prop parented to the head that happens to be called a hand.
  r.add("LeftHand", "mixamorig:Head");
  expectBones(r, {{Bone::LeftHand, "mixamorig:LeftHand"}});
}

// ── Retargeting ────────────────────────────────────────────────────────────

namespace {

// A stick figure in the frame: y up, facing -z, its left at +x, the floor at
// y = 0. `size` scales it; `armDrop` lowers both arms from a T-pose (radians:
// pi / 4 is an A-pose). Rest rotations are whatever `rest` says per bone, as
// rigs orient their joints however they like.
struct Figure {
  PhHumanoidPose pose;

  explicit Figure(double size = 1.0, double armDrop = 0.0,
                  unsigned restSeed = 0) {
    std::mt19937 random(restSeed);
    std::uniform_real_distribution<double> angle(-kPi, kPi);
    const auto put = [&](Bone b, Vec3 at) {
      PhHumanoidBonePose &bone = pose[b];
      bone.present = true;
      bone.rest.position = PhVector3d(Vec3(at * size));
      Quat rest = Quat::Identity();
      if (restSeed)
        rest = Quat(Eigen::AngleAxisd(angle(random), Vec3::UnitX()) *
                    Eigen::AngleAxisd(angle(random), Vec3::UnitY()) *
                    Eigen::AngleAxisd(angle(random), Vec3::UnitZ()));
      bone.rest.rotation = PhQuaterniond(rest);
      bone.now = bone.rest;
    };
    put(Bone::Hips, {0, 1.0, 0});
    put(Bone::Spine, {0, 1.1, 0});
    put(Bone::Chest, {0, 1.25, 0});
    put(Bone::UpperChest, {0, 1.4, 0});
    put(Bone::Neck, {0, 1.5, 0});
    put(Bone::Head, {0, 1.6, 0});
    for (bool right : {false, true}) {
      const double x = right ? -1.0 : 1.0;
      const auto side = [&](Bone left) {
        return static_cast<Bone>(
            static_cast<size_t>(left) +
            (right ? (left >= Bone::LeftThumbMetacarpal ? 15 : 4) : 0));
      };
      const Vec3 shoulder(0.15 * x, 1.45, 0);
      // The arm hangs down from the shoulder by armDrop.
      const Vec3 along(std::cos(armDrop) * x, -std::sin(armDrop), 0);
      put(side(Bone::LeftShoulder), {0.05 * x, 1.45, 0});
      put(side(Bone::LeftUpperArm), shoulder);
      put(side(Bone::LeftLowerArm), shoulder + 0.3 * along);
      put(side(Bone::LeftHand), shoulder + 0.55 * along);
      put(side(Bone::LeftMiddleProximal), shoulder + 0.65 * along);
      put(side(Bone::LeftUpperLeg), {0.1 * x, 0.95, 0});
      put(side(Bone::LeftLowerLeg), {0.1 * x, 0.5, 0});
      put(side(Bone::LeftFoot), {0.1 * x, 0.08, 0});
      put(side(Bone::LeftToes), {0.1 * x, 0.0, -0.12});
    }
  }

  // Turns a bone in the frame by `turn` (about its own joint), carrying the
  // bones under it along.
  void turn(Bone b, const Quat &turn) {
    const Vec3 pivot = pose[b].now.position.toEigen();
    for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
      if (!below(static_cast<Bone>(i), b))
        continue;
      PhHumanoidBonePose &bone = pose.bones[i];
      bone.now.rotation =
          PhQuaterniond((turn * bone.now.rotation.toEigen()).normalized());
      if (static_cast<Bone>(i) != b)
        bone.now.position = PhVector3d(
            Vec3(pivot + turn * (bone.now.position.toEigen() - pivot)));
    }
  }
  static bool below(Bone bone, Bone ancestor) {
    for (Bone at = bone; at != Bone::Count; at = phHumanoidParent(at))
      if (at == ancestor)
        return true;
    return false;
  }

  // Where the bone points now (towards `child`), given its rotation now.
  Vec3 direction(Bone b, Bone child,
                 const std::optional<PhQuaterniond> &now = {}) const {
    const Quat rest = pose[b].rest.rotation.toEigen();
    const Quat at = now ? now->toEigen() : pose[b].now.rotation.toEigen();
    const Vec3 offset =
        pose[child].rest.position.toEigen() - pose[b].rest.position.toEigen();
    return (at * rest.inverse() * offset).normalized();
  }
};

double angleBetween(const Vec3 &a, const Vec3 &b) {
  return std::acos(std::clamp(a.normalized().dot(b.normalized()), -1.0, 1.0));
}

} // namespace

TEST(PhHumanoidRetarget, AFigureTakesItsOwnPoseAsItIs) {
  Figure source, target;
  source.turn(Bone::LeftUpperArm, Quat(Eigen::AngleAxisd(-1.0, Vec3::UnitZ())));
  source.turn(Bone::Head, Quat(Eigen::AngleAxisd(0.4, Vec3::UnitY())));
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  for (Bone b : {Bone::LeftUpperArm, Bone::LeftHand, Bone::Head, Bone::Hips}) {
    ASSERT_TRUE(result.rotations[static_cast<size_t>(b)]);
    EXPECT_GT(std::abs(result.rotations[static_cast<size_t>(b)]->toEigen().dot(
                  source.pose[b].now.rotation.toEigen())),
              1.0 - 1e-9)
        << phHumanoidBoneName(b);
  }
  ASSERT_TRUE(result.hipsPosition);
  EXPECT_LT((result.hipsPosition->toEigen() - Vec3(0, 1, 0)).norm(), 1e-9);
}

TEST(PhHumanoidRetarget, AnAPoseFigureOfOtherJointsFollowsATPose) {
  Figure source;                    // T-pose, unturned joints
  Figure target(1.0, kPi / 4.0, 7); // A-pose, joints turned at random
  // Arms forward: a quarter turn about up, each the way that takes it to the
  // front (-z).
  source.turn(Bone::LeftUpperArm,
              Quat(Eigen::AngleAxisd(kPi / 2.0, Vec3::UnitY())));
  source.turn(Bone::RightUpperArm,
              Quat(Eigen::AngleAxisd(-kPi / 2.0, Vec3::UnitY())));
  source.turn(Bone::LeftLowerArm, Quat(Eigen::AngleAxisd(0.8, Vec3::UnitX())));
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  for (auto [b, child] : {std::pair{Bone::LeftUpperArm, Bone::LeftLowerArm},
                          std::pair{Bone::RightUpperArm, Bone::RightLowerArm},
                          std::pair{Bone::LeftLowerArm, Bone::LeftHand},
                          std::pair{Bone::Spine, Bone::Chest},
                          std::pair{Bone::LeftUpperLeg, Bone::LeftLowerLeg}}) {
    ASSERT_TRUE(result.rotations[static_cast<size_t>(b)]);
    EXPECT_LT(
        angleBetween(target.direction(b, child,
                                      result.rotations[static_cast<size_t>(b)]),
                     source.direction(b, child)),
        1e-6)
        << phHumanoidBoneName(b);
  }
  EXPECT_LT(
      angleBetween(source.direction(Bone::LeftUpperArm, Bone::LeftLowerArm),
                   Vec3(0, 0, -1)),
      1e-9);
}

TEST(PhHumanoidRetarget, TheHipsTravelAsFarAsTheLegsAreLong) {
  Figure source;
  Figure target(2.0);
  for (auto &bone : source.pose.bones) {
    bone.now.position =
        PhVector3d(Vec3(bone.now.position.toEigen() + Vec3(0.3, -0.1, 0.2)));
  }
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  EXPECT_NEAR(result.scale, 2.0, 1e-9);
  ASSERT_TRUE(result.hipsPosition);
  EXPECT_LT((result.hipsPosition->toEigen() - Vec3(0.6, 1.8, 0.4)).norm(),
            1e-9);

  // Unscaled travel: across as far as the source went, still as high as the
  // target's legs make it.
  PhHumanoidRetargetOptions along;
  along.scaleTravel = false;
  const auto unscaled = phRetargetHumanoid(source.pose, target.pose, along);
  ASSERT_TRUE(unscaled.hipsPosition);
  EXPECT_LT((unscaled.hipsPosition->toEigen() - Vec3(0.3, 1.8, 0.2)).norm(),
            1e-9);

  PhHumanoidRetargetOptions still;
  still.translateHips = false;
  EXPECT_FALSE(
      phRetargetHumanoid(source.pose, target.pose, still).hipsPosition);
}

TEST(PhHumanoidRetarget, AFigureFacingTheOtherWayRaisesItsOwnLeftArm) {
  Figure source;
  Figure target;
  // The target faces +z: the same figure turned half round.
  const Quat round(Eigen::AngleAxisd(kPi, Vec3::UnitY()));
  for (auto &bone : target.pose.bones)
    for (PhKinematicPose *p : {&bone.rest, &bone.now}) {
      p->position = PhVector3d(Vec3(round * p->position.toEigen()));
      p->rotation = PhQuaterniond(Quat(round * p->rotation.toEigen()));
    }
  // The source's left arm forward (to -z, its front).
  source.turn(Bone::LeftUpperArm,
              Quat(Eigen::AngleAxisd(kPi / 2.0, Vec3::UnitY())));
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  const auto &arm = result.rotations[static_cast<size_t>(Bone::LeftUpperArm)];
  ASSERT_TRUE(arm);
  // The target's front is +z.
  EXPECT_LT(angleBetween(
                target.direction(Bone::LeftUpperArm, Bone::LeftLowerArm, arm),
                Vec3(0, 0, 1)),
            1e-6);
}

TEST(PhHumanoidRetarget, ATargetWithoutAChestStillLeansAsTheSourceDoes) {
  Figure source;
  Figure target(1.0, 0.0, 3);
  target.pose[Bone::Chest].present = false;
  source.turn(Bone::Chest, Quat(Eigen::AngleAxisd(0.5, Vec3::UnitX())));
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  EXPECT_FALSE(result.rotations[static_cast<size_t>(Bone::Chest)]);
  const auto &upper = result.rotations[static_cast<size_t>(Bone::UpperChest)];
  ASSERT_TRUE(upper);
  EXPECT_LT(angleBetween(target.direction(Bone::UpperChest, Bone::Neck, upper),
                         source.direction(Bone::UpperChest, Bone::Neck)),
            1e-6);
}

TEST(PhHumanoidRetarget, PointsWithoutTurnsStillAimTheBones) {
  Figure source;
  source.turn(Bone::LeftUpperArm, Quat(Eigen::AngleAxisd(-1.2, Vec3::UnitZ())));
  const Vec3 aim = source.direction(Bone::LeftUpperArm, Bone::LeftLowerArm);
  for (auto &bone : source.pose.bones)
    bone.hasRotation = false;
  Figure target(1.0, kPi / 4.0, 11);
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  const auto &arm = result.rotations[static_cast<size_t>(Bone::LeftUpperArm)];
  ASSERT_TRUE(arm);
  EXPECT_LT(
      angleBetween(
          target.direction(Bone::LeftUpperArm, Bone::LeftLowerArm, arm), aim),
      1e-6);
}

TEST(PhHumanoidRetarget, HandsReachAsFarAsTheFiguresReach) {
  Figure source;
  Figure target;
  // The target's arms half as long again, for the same body.
  for (bool right : {false, true}) {
    const auto side = [&](Bone left) {
      return static_cast<Bone>(static_cast<size_t>(left) + (right ? 4 : 0));
    };
    const Vec3 shoulder =
        target.pose[side(Bone::LeftUpperArm)].rest.position.toEigen();
    for (Bone b : {side(Bone::LeftLowerArm), side(Bone::LeftHand)}) {
      auto &bone = target.pose[b];
      bone.rest.position = PhVector3d(
          Vec3(shoulder + 1.5 * (bone.rest.position.toEigen() - shoulder)));
      bone.now = bone.rest;
    }
  }
  const auto middle = [](const Figure &f) {
    return Vec3(0.5 * (f.pose[Bone::LeftUpperArm].now.position.toEigen() +
                       f.pose[Bone::RightUpperArm].now.position.toEigen()));
  };

  // Held out in a T, the target's hands reach as far as its arms go.
  const auto out = phRetargetHumanoid(source.pose, target.pose);
  for (auto [side, hand] :
       {std::pair{0, Bone::LeftHand}, std::pair{1, Bone::RightHand}}) {
    ASSERT_TRUE(out.handReach[side]);
    EXPECT_LT((out.handReach[side]->toEigen() -
               (target.pose[hand].rest.position.toEigen() - middle(target)))
                  .norm(),
              1e-9);
  }

  // Hands meeting in front meet.
  const double inward = std::asin(0.15 / 0.55);
  source.turn(Bone::LeftUpperArm,
              Quat(Eigen::AngleAxisd(kPi / 2.0 + inward, Vec3::UnitY())));
  source.turn(Bone::RightUpperArm,
              Quat(Eigen::AngleAxisd(-kPi / 2.0 - inward, Vec3::UnitY())));
  ASSERT_LT((source.pose[Bone::LeftHand].now.position.toEigen() -
             source.pose[Bone::RightHand].now.position.toEigen())
                .norm(),
            1e-9);
  const auto clap = phRetargetHumanoid(source.pose, target.pose);
  ASSERT_TRUE(clap.handReach[0] && clap.handReach[1]);
  EXPECT_LT(
      (clap.handReach[0]->toEigen() - clap.handReach[1]->toEigen()).norm(),
      1e-9);
  EXPECT_LT(clap.handReach[0]->toEigen().z(), -0.1); // in front

  // A hand the device lost reaches nowhere.
  source.pose[Bone::RightHand].confidence = 0.0f;
  const auto lost = phRetargetHumanoid(source.pose, target.pose);
  EXPECT_TRUE(lost.handReach[0]);
  EXPECT_FALSE(lost.handReach[1]);
}

TEST(PhHumanoidRetarget, TheForearmTakesItsShareOfTheHandsRoll) {
  const auto twist = [](Quat q, const Vec3 &axis) {
    if (q.w() < 0)
      q.coeffs() = -q.coeffs();
    return 2.0 * std::atan2(q.vec().dot(axis), q.w());
  };
  const Vec3 forearm = Vec3::UnitX(); // the left arm, held out in a T
  Figure target(1.0, 0.0, 5);         // its joints turned at random
  const auto rollOf = [&](const PhHumanoidRetarget &result, Bone from,
                          Bone to) {
    const auto turn = [&](Bone b) {
      return Quat(result.rotations[static_cast<size_t>(b)]->toEigen() *
                  target.pose[b].rest.rotation.toEigen().inverse());
    };
    return twist(turn(from).inverse() * turn(to), forearm);
  };

  // The source rolls its hand alone, all of it at the wrist.
  Figure source;
  source.turn(Bone::LeftHand, Quat(Eigen::AngleAxisd(1.2, forearm)));
  PhHumanoidRetargetOptions half;
  half.forearmTwist = 0.5;
  const auto shared = phRetargetHumanoid(source.pose, target.pose, half);
  EXPECT_NEAR(rollOf(shared, Bone::LeftUpperArm, Bone::LeftLowerArm), 0.6,
              1e-9);
  EXPECT_NEAR(rollOf(shared, Bone::LeftLowerArm, Bone::LeftHand), 0.6, 1e-9);
  // The forearm still points where it did; the hand is turned as it was.
  EXPECT_LT(angleBetween(
                target.direction(
                    Bone::LeftLowerArm, Bone::LeftHand,
                    shared.rotations[static_cast<size_t>(Bone::LeftLowerArm)]),
                forearm),
            1e-9);
  PhHumanoidRetargetOptions none;
  none.forearmTwist = 0.0;
  const auto atWrist = phRetargetHumanoid(source.pose, target.pose, none);
  EXPECT_GT(
      std::abs(
          shared.rotations[static_cast<size_t>(Bone::LeftHand)]->toEigen().dot(
              atWrist.rotations[static_cast<size_t>(Bone::LeftHand)]
                  ->toEigen())),
      1.0 - 1e-12);
  EXPECT_NEAR(rollOf(atWrist, Bone::LeftUpperArm, Bone::LeftLowerArm), 0.0,
              1e-9);
  // The other arm, not rolled, is left alone.
  EXPECT_NEAR(rollOf(shared, Bone::RightUpperArm, Bone::RightLowerArm), 0.0,
              1e-9);

  // A source that shares it out already comes out the same.
  Figure sharing;
  sharing.turn(Bone::LeftLowerArm, Quat(Eigen::AngleAxisd(0.6, forearm)));
  sharing.turn(Bone::LeftHand, Quat(Eigen::AngleAxisd(0.6, forearm)));
  const auto again = phRetargetHumanoid(sharing.pose, target.pose, half);
  for (Bone b : {Bone::LeftLowerArm, Bone::LeftHand})
    EXPECT_GT(std::abs(again.rotations[static_cast<size_t>(b)]->toEigen().dot(
                  shared.rotations[static_cast<size_t>(b)]->toEigen())),
              1.0 - 1e-12)
        << phHumanoidBoneName(b);
}

// Points only: a bone everything it points at is lost cannot be aimed, so it
// is lost too -- not turned as its parent is -- while its parent, aimed past
// it at the hand, still follows.
TEST(PhHumanoidRetarget, ABoneThatCannotBeAimedIsLost) {
  Figure source, target;
  for (auto &bone : source.pose.bones)
    bone.hasRotation = false;
  source.pose[Bone::LeftHand].confidence = 0.0f;
  source.pose[Bone::LeftMiddleProximal].confidence = 0.0f;
  auto result = phRetargetHumanoid(source.pose, target.pose);
  EXPECT_FALSE(result.rotations[static_cast<size_t>(Bone::LeftLowerArm)]);
  EXPECT_TRUE(result.rotations[static_cast<size_t>(Bone::LeftUpperArm)]);
  EXPECT_FALSE(result.handReach[0]) << "no hand to reach for";

  // The elbow lost and the hand seen: the upper arm aims at the hand, and the
  // hand still says where the arm reaches.
  Figure elbowless;
  for (auto &bone : elbowless.pose.bones)
    bone.hasRotation = false;
  elbowless.pose[Bone::LeftLowerArm].confidence = 0.0f;
  result = phRetargetHumanoid(elbowless.pose, target.pose);
  EXPECT_TRUE(result.rotations[static_cast<size_t>(Bone::LeftUpperArm)]);
  EXPECT_TRUE(result.handReach[0]);
}

TEST(PhHumanoidRetarget, ALostBoneIsLeftAsTheTargetHasIt) {
  Figure source, target;
  source.pose[Bone::LeftHand].confidence = 0.0f;
  const auto result = phRetargetHumanoid(source.pose, target.pose);
  EXPECT_FALSE(result.rotations[static_cast<size_t>(Bone::LeftHand)]);
  EXPECT_TRUE(result.rotations[static_cast<size_t>(Bone::LeftLowerArm)]);
}
