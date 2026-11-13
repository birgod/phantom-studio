#include "PhKimodoRuntime.hpp"
#include "PhKimodoSkeleton.hpp"
#include <PhBvh.hpp>
#include <PhFilePath.hpp>
#include <PhHumanoid.hpp>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <gtest/gtest.h>
#include <vector>

namespace {

// kimodo.cpp's soma30 skeleton (from NVIDIA Kimodo's definitions).
PhKimodoSkeleton soma30() {
  PhKimodoSkeleton s;
  s.key = "soma30";
  s.names = {"Hips",
             "Spine1",
             "Spine2",
             "Chest",
             "Neck1",
             "Neck2",
             "Head",
             "Jaw",
             "LeftEye",
             "RightEye",
             "LeftShoulder",
             "LeftArm",
             "LeftForeArm",
             "LeftHand",
             "LeftHandThumbEnd",
             "LeftHandMiddleEnd",
             "RightShoulder",
             "RightArm",
             "RightForeArm",
             "RightHand",
             "RightHandThumbEnd",
             "RightHandMiddleEnd",
             "LeftLeg",
             "LeftShin",
             "LeftFoot",
             "LeftToeBase",
             "RightLeg",
             "RightShin",
             "RightFoot",
             "RightToeBase"};
  s.parents = {-1, 0, 1,  2,  3,  4,  5,  6, 6,  6,  3,  10, 11, 12, 13,
               13, 3, 16, 17, 18, 19, 19, 0, 22, 23, 24, 0,  26, 27, 28};
  s.offsets = {{0, 0, 0},
               {-.00013727F, .0500376256F, -.00053726669F},
               {0, .0712530139F, -.000298248546F},
               {0, .0755006305F, -.00815970992F},
               {-.00181676517F, .263112953F, -.00553348292F},
               {0, .0770939664F, .0230258546F},
               {0, .0612891595F, .0195370861F},
               {2.63687901e-5F, .0047559225F, .0309494062F},
               {.0320638079F, .0538020513F, .0758688308F},
               {-.0322244017F, .05361869F, .0755823359F},
               {.0162165175F, .232371641F, .0511341324F},
               {.149198457F, 0, -.0550232576F},
               {.287393078F, 0, -2.58787737e-5F},
               {.270939812F, 0, 2.60897248e-5F},
               {.122686267F, -.0322017573F, .0483306876F},
               {.190119595F, -.00312878387F, -.000339570373F},
               {-.0138011824F, .231803086F, .0521415786F},
               {-.150371962F, 0, -.0554560437F},
               {-.287366393F, 0, -2.59709359e-5F},
               {-.271336198F, 0, 2.61269368e-5F},
               {-.122642483F, -.0321145448F, .0480403904F},
               {-.190005945F, -.00306615542F, -.0003157343F},
               {.10043214F, -.0843452671F, .0259565473F},
               {0, -.432217537F, -.00802912805F},
               {0, -.421550959F, -.0348152298F},
               {0, -.0505947206F, .132315294F},
               {-.10047278F, -.0829525995F, .0262031695F},
               {0, -.433622059F, -.00805555828F},
               {0, -.421173943F, -.0347839785F},
               {0, -.0507960932F, .132841956F}};
  return s;
}

// `frames` frames of the rest pose, the root at `root` (Kimodo's frame).
PhBvhTake restTake(const PhKimodoSkeleton &s, size_t frames,
                   std::array<float, 3> root,
                   std::vector<float> *rotationsOut = nullptr) {
  std::vector<float> rotations(frames * s.names.size() * 4, 0.0f);
  for (size_t i = 3; i < rotations.size(); i += 4)
    rotations[i] = 1.0f;
  std::vector<float> roots;
  for (size_t f = 0; f < frames; ++f)
    roots.insert(roots.end(), root.begin(), root.end());
  if (rotationsOut)
    *rotationsOut = rotations;
  return phKimodoTake(s, frames, rotations, roots);
}

int jointNamed(const PhBvhTake &take, std::string_view name) {
  for (size_t j = 0; j < take.joints.size(); ++j)
    if (take.joints[j].name == name)
      return static_cast<int>(j);
  return -1;
}

} // namespace

TEST(PhKimodoSkeletonTest, SomaJointsGoByVrmNames) {
  EXPECT_EQ(phKimodoJointName("soma30", "LeftLeg"), "leftUpperLeg");
  EXPECT_EQ(phKimodoJointName("soma30", "LeftShin"), "leftLowerLeg");
  EXPECT_EQ(phKimodoJointName("soma30", "RightForeArm"), "rightLowerArm");
  EXPECT_EQ(phKimodoJointName("soma30", "Chest"), "upperChest");
  EXPECT_EQ(phKimodoJointName("soma30", "Neck2"), "Neck2");
  EXPECT_EQ(phKimodoJointName("g1skel34", "left_knee_skel"), "left_knee_skel");
}

// What a retarget will make of the take: every body bone, the thigh as the
// thigh (SOMA's own names would give the calf).
TEST(PhKimodoSkeletonTest, HumanoidBonesAreRecognised) {
  const PhKimodoSkeleton s = soma30();
  const PhBvhTake take = restTake(s, 1, {0, 1, 0});
  std::vector<PhHumanoidJointName> joints;
  for (const auto &joint : take.joints)
    joints.push_back({joint.name, joint.parent});
  const auto bones = phGuessHumanoidBones(joints);
  const auto bone = [&](PhHumanoidBone b) {
    const int j = bones[static_cast<size_t>(b)];
    return j < 0 ? std::string("(none)") : s.names[static_cast<size_t>(j)];
  };
  EXPECT_EQ(bone(PhHumanoidBone::Hips), "Hips");
  EXPECT_EQ(bone(PhHumanoidBone::Spine), "Spine1");
  EXPECT_EQ(bone(PhHumanoidBone::Chest), "Spine2");
  EXPECT_EQ(bone(PhHumanoidBone::UpperChest), "Chest");
  EXPECT_EQ(bone(PhHumanoidBone::Neck), "Neck1");
  EXPECT_EQ(bone(PhHumanoidBone::Head), "Head");
  for (const auto &[b, name] :
       std::initializer_list<std::pair<PhHumanoidBone, const char *>>{
           {PhHumanoidBone::LeftUpperLeg, "LeftLeg"},
           {PhHumanoidBone::LeftLowerLeg, "LeftShin"},
           {PhHumanoidBone::LeftFoot, "LeftFoot"},
           {PhHumanoidBone::LeftToes, "LeftToeBase"},
           {PhHumanoidBone::RightUpperLeg, "RightLeg"},
           {PhHumanoidBone::RightLowerLeg, "RightShin"},
           {PhHumanoidBone::LeftShoulder, "LeftShoulder"},
           {PhHumanoidBone::LeftUpperArm, "LeftArm"},
           {PhHumanoidBone::LeftLowerArm, "LeftForeArm"},
           {PhHumanoidBone::LeftHand, "LeftHand"},
           {PhHumanoidBone::RightUpperArm, "RightArm"},
           {PhHumanoidBone::RightHand, "RightHand"}})
    EXPECT_EQ(bone(b), name) << phHumanoidBoneName(b);
}

// Kimodo is right handed and faces +Z; the take is in the engine's frame, the
// mirror through depth: x and y kept, z negated, rotations about x and y
// reversed.
TEST(PhKimodoSkeletonTest, TakeIsInTheEngineFrame) {
  const PhKimodoSkeleton s = soma30();
  std::vector<float> rotations;
  PhBvhTake take = restTake(s, 2, {0.1f, 0.9f, 0.25f}, &rotations);
  ASSERT_EQ(take.frameCount(), 2u);
  EXPECT_DOUBLE_EQ(take.frameTime, 1.0 / 30.0);

  const int hips = jointNamed(take, "hips");
  ASSERT_EQ(hips, 0);
  EXPECT_TRUE(take.joints[0].positions);
  EXPECT_FALSE(take.joints[1].positions);
  EXPECT_TRUE(take.positions[1][0].isApprox(PhVector3f(0.1f, 0.9f, -0.25f)));

  // The left arm still reaches to +x; the toes now point to -z.
  const int arm = jointNamed(take, "leftLowerArm");
  ASSERT_GE(arm, 0);
  EXPECT_GT(take.joints[static_cast<size_t>(arm)].offset.x(), 0.25f);
  const int toes = jointNamed(take, "leftToes");
  ASSERT_GE(toes, 0);
  EXPECT_LT(take.joints[static_cast<size_t>(toes)].offset.z(), -0.1f);

  // A quarter turn about +y in Kimodo turns its forward (+z) to +x; here the
  // same turn takes the mirrored forward (-z) to the mirrored +x, which is
  // +x.
  const float h = std::sqrt(0.5f);
  rotations[1] = h; // hips, frame 0: (x, y, z, w) = (0, h, 0, h)
  rotations[3] = h;
  std::vector<float> roots(6, 0.0f);
  take = phKimodoTake(s, 2, rotations, roots);
  const PhVector3f forward = take.rotations[0][0] * -PhVector3f::UnitZ();
  EXPECT_TRUE(forward.isApprox(PhVector3f(1, 0, 0), 1e-5f))
      << forward.transpose();
}

TEST(PhKimodoSkeletonTest, MismatchedSizesGiveNothing) {
  const PhKimodoSkeleton s = soma30();
  std::vector<float> rotations(30 * 4 - 1, 0.0f);
  std::vector<float> roots(3, 0.0f);
  EXPECT_EQ(phKimodoTake(s, 1, rotations, roots).frameCount(), 0u);
}

TEST(PhKimodoSkeletonTest, TakeSurvivesBvh) {
  const PhKimodoSkeleton s = soma30();
  const PhBvhTake take = restTake(s, 3, {0, 0.95f, 0});
  PhBvhTake read;
  std::string error;
  ASSERT_TRUE(phDecodeBvh(phEncodeBvh(take), read, 0.01, &error)) << error;
  EXPECT_EQ(read.frameCount(), 3u);
  EXPECT_GE(jointNamed(read, "leftUpperLeg"), 0);
  EXPECT_TRUE(read.positions[2][0].isApprox(PhVector3f(0, 0.95f, 0), 1e-4f));
}

TEST(PhKimodoRuntimeTest, NoModelSaysSo) {
  PhKimodoRuntime runtime;
  PhKimodoRequest request;
  request.segments = {{"a person waves", 2.0}};
  const PhKimodoResult result = runtime.generate(PhKimodoConfig{}, request);
  EXPECT_EQ(result.take.frameCount(), 0u);
  EXPECT_FALSE(result.error.empty());
}

// Generates with real weights: KIMODO_TEST_MOTION_MODEL (a SOMA checkpoint)
// and KIMODO_TEST_TEXT_ENCODER. Few steps, so it is about the plumbing, not
// the motion.
TEST(PhKimodoRuntimeTest, GeneratesWithWeights) {
  const char *motion = std::getenv("KIMODO_TEST_MOTION_MODEL");
  const char *text = std::getenv("KIMODO_TEST_TEXT_ENCODER");
  if (!motion || !text)
    GTEST_SKIP() << "KIMODO_TEST_MOTION_MODEL / KIMODO_TEST_TEXT_ENCODER unset";

  const auto cache =
      std::filesystem::temp_directory_path() / "PhantomKimodoTest" / "cache";
  std::filesystem::remove_all(cache);
  PhFilePath::setCacheRoot(cache);

  PhKimodoConfig config;
  config.motionModel = motion;
  config.textEncoder = text;
  config.diffusionSteps = 2;
  PhKimodoRuntime runtime;

  PhKimodoRequest request;
  request.seed = 7;
  request.segments = {{"a person walks forward", 1.0}};
  PhKimodoResult result = runtime.generate(config, request);
  ASSERT_TRUE(result.error.empty()) << result.error;
  EXPECT_EQ(result.take.frameCount(), 30u);
  EXPECT_EQ(result.take.joints.size(), 30u);
  EXPECT_EQ(result.take.joints[0].name, "hips");
  const float hipsHeight = result.take.positions[0][0].y();
  EXPECT_GT(hipsHeight, 0.5f);
  EXPECT_LT(hipsHeight, 1.5f);
  // The prompt's embedding is kept on disk.
  EXPECT_FALSE(std::filesystem::is_empty(cache / "kimodo" / "embeddings"));

  // Again, from the cached embedding: no encoding, so well under the first.
  const auto started = std::chrono::steady_clock::now();
  PhKimodoResult again = runtime.generate(config, request);
  ASSERT_TRUE(again.error.empty()) << again.error;
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::seconds(5));
  // Same seed, same prompt: the same motion.
  EXPECT_TRUE(again.take.positions[29][0].isApprox(result.take.positions[29][0],
                                                   1e-4f));

  // Two prompts, continued from one to the other.
  request.segments = {{"a person walks forward", 1.0},
                      {"a person stops and waves", 1.0}};
  result = runtime.generate(config, request);
  ASSERT_TRUE(result.error.empty()) << result.error;
  EXPECT_EQ(result.take.frameCount(), 60u);
}
