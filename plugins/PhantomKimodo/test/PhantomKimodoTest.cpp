#include <codec/3d/PhBvh.hpp>
#include <kinematics/PhHumanoid.hpp>
#include <os/PhFilePath.hpp>
#include "PhKimodoDownload.hpp"
#include "PhKimodoMotionResource.hpp"
#include "PhKimodoPerformance.hpp"
#include "PhKimodoRuntime.hpp"
#include "PhKimodoSha256.hpp"
#include "PhKimodoSkeleton.hpp"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <vector>

#include <gtest/gtest.h>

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

// FIPS 180-4's examples, and a message fed in uneven pieces across the
// 64-byte blocks.
TEST(PhKimodoSha256Test, KnownDigests) {
  const auto digest = [](std::string_view text) {
    PhKimodoSha256 hash;
    hash.update(text.data(), text.size());
    return hash.hex();
  };
  EXPECT_EQ(digest(""),
            "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  EXPECT_EQ(digest("abc"),
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  EXPECT_EQ(digest("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

  const std::string million(1000000, 'a');
  PhKimodoSha256 pieces;
  for (size_t at = 0, step = 1; at < million.size();
       at += step, step = step % 97 + 13)
    pieces.update(million.data() + at, std::min(step, million.size() - at));
  EXPECT_EQ(pieces.hex(),
            "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

// The weights' pinned files, and where they go.
TEST(PhKimodoDownloadTest, ModelSetsArePinned) {
  const auto q8 = phKimodoModelSet(PhKimodoTextQuantization::Q8_0);
  const auto q4 = phKimodoModelSet(PhKimodoTextQuantization::Q4_K_M);
  EXPECT_STREQ(q8.motion.path, "models/kimodo-soma-rp-v1.1-f32.gguf");
  EXPECT_STREQ(q8.text.path, "Llama-3-Kimodo-Q8_0.gguf");
  EXPECT_STREQ(q4.text.path, "Llama-3-Kimodo-Q4_K_M.gguf");
  EXPECT_STREQ(q4.tokenizer.path, "tokenizer.gguf");
  for (const auto &file : {q8.motion, q8.text, q8.tokenizer, q4.text}) {
    EXPECT_EQ(std::string_view(file.sha256).size(), 64u);
    EXPECT_EQ(std::string_view(file.revision).size(), 40u);
  }
  // The text encoder and its tokenizer side by side, as kimodo.cpp wants.
  const std::filesystem::path root = "models";
  EXPECT_EQ(phKimodoModelPath(q8.text, root).parent_path(),
            phKimodoModelPath(q8.tokenizer, root).parent_path());
  EXPECT_FALSE(phKimodoModelPresent(q8.tokenizer, root / "nowhere"));
}

// Downloads the tokenizer (7 MB) for real: Hugging Face's redirect to its
// CDN, the size and SHA-256 check, and that a second call keeps what is
// there. KIMODO_TEST_DOWNLOAD=1 runs it.
TEST(PhKimodoDownloadTest, DownloadsAndChecksTheTokenizer) {
  if (!std::getenv("KIMODO_TEST_DOWNLOAD"))
    GTEST_SKIP() << "KIMODO_TEST_DOWNLOAD unset";
  const auto directory =
      std::filesystem::temp_directory_path() / "PhantomKimodoTest" / "models";
  std::filesystem::remove_all(directory);
  const auto tokenizer =
      phKimodoModelSet(PhKimodoTextQuantization::Q8_0).tokenizer;

  uint64_t last = 0;
  EXPECT_EQ(phKimodoDownload(tokenizer, directory,
                             [&](uint64_t received) {
                               last = received;
                               return true;
                             }),
            "");
  EXPECT_EQ(last, tokenizer.bytes);
  EXPECT_TRUE(phKimodoModelPresent(tokenizer, directory));

  bool asked = false;
  EXPECT_EQ(phKimodoDownload(tokenizer, directory,
                             [&](uint64_t) { return asked = true; }),
            "");
  EXPECT_FALSE(asked); // kept, not fetched again

  // Stopped halfway: nothing left in place.
  std::filesystem::remove_all(directory);
  EXPECT_EQ(
      phKimodoDownload(tokenizer, directory,
                       [](uint64_t received) { return received < 1000000; }),
      "Stopped.");
  EXPECT_FALSE(
      std::filesystem::exists(phKimodoModelPath(tokenizer, directory)));
}

TEST(PhKimodoRuntimeTest, PromptLinesAreParts) {
  const auto parts = phKimodoSegments(
      "  a person walks forward \r\n\n\tthen waves\n   \n", 3.0);
  ASSERT_EQ(parts.size(), 2u);
  EXPECT_EQ(parts[0].prompt, "a person walks forward");
  EXPECT_EQ(parts[1].prompt, "then waves");
  EXPECT_DOUBLE_EQ(parts[1].seconds, 3.0);
  EXPECT_TRUE(phKimodoSegments(" \n\t\n", 3.0).empty());
}

// A motion that is no asset of a project has nowhere to put its BVH: it says
// so rather than generating.
TEST(PhKimodoMotionResourceTest, UnsavedMotionDoesNotGenerate) {
  PhKimodoMotionResource motion;
  motion.setPrompt("a person waves");
  EXPECT_FALSE(motion.generate());
  EXPECT_FALSE(motion.isGenerating());
  EXPECT_FALSE(motion.getStatus().message.empty());

  motion.setSeconds(60.0);
  EXPECT_DOUBLE_EQ(motion.getSeconds(), PhKimodoRuntime::kMaxSegmentSeconds);
  motion.setSeed(-5);
  EXPECT_EQ(motion.getSeed(), 0);
}

TEST(PhKimodoRuntimeTest, NoModelSaysSo) {
  PhKimodoRuntime runtime;
  PhKimodoRequest request;
  request.segments = {{"a person waves", 2.0}};
  const PhKimodoResult result = runtime.generate(PhKimodoConfig{}, request);
  EXPECT_EQ(result.take.frameCount(), 0u);
  EXPECT_FALSE(result.error.empty());
}

// A pose taken to continue from is turned and moved to where a motion starts:
// root at the origin, facing as the rest pose does.
TEST(PhKimodoRuntimeTest, PoseIsMadeCanonical) {
  const PhKimodoSkeleton s = soma30();
  PhBvhTake take = restTake(s, 1, {0, 0.9f, 0});
  const PhQuaternionf turned(PhVector3f::UnitY(), 0.8f);
  take.rotations[0][0] = turned;
  take.positions[0][0] = PhVector3f(2.0f, 0.9f, 3.0f);

  const PhKimodoConstraint kept =
      phKimodoPoseConstraint(take, 0, 1.5, PhKimodoConstraintKind::FullBody);
  EXPECT_DOUBLE_EQ(kept.seconds, 1.5);
  EXPECT_TRUE(kept.root.isApprox(PhVector3f(2.0f, 0.9f, 3.0f)));
  EXPECT_TRUE(kept.rotations[0].isApprox(turned));

  const PhKimodoConstraint start = phKimodoPoseConstraint(
      take, 0, 0.0, PhKimodoConstraintKind::FullBody, true);
  EXPECT_TRUE(start.root.isApprox(PhVector3f(0.0f, 0.9f, 0.0f)));
  EXPECT_GT(std::abs(start.rotations[0].normalized().w()), 0.99999f)
      << start.rotations[0].angle();
  ASSERT_EQ(start.rotations.size(), s.names.size());
}

// A take whose root walks along x, one centimetre a frame from `from`.
PhBvhTake walkingTake(const PhKimodoSkeleton &s, size_t frames, float from) {
  PhBvhTake take = restTake(s, frames, {0, 0.9f, 0});
  for (size_t f = 0; f < frames; ++f)
    take.positions[f][0] = PhVector3f(from + 0.01f * f, 0.9f, 0.0f);
  return take;
}

// Parts play one after another; a part that continues leaves out the frame
// it repeats; playing that catches up holds the last frame and goes on from
// it when more comes.
TEST(PhKimodoPerformanceTest, PlaysPartsAndWaits) {
  const PhKimodoSkeleton s = soma30();
  PhKimodoPerformance performance;
  EXPECT_TRUE(performance.waiting());
  PhKimodoPerformance::Pose pose;
  EXPECT_FALSE(performance.pose(pose));

  performance.append(walkingTake(s, 31, 0.0f), false); // 1 s
  EXPECT_NEAR(performance.ahead(), 1.0, 1e-9);
  performance.advance(0.5);
  ASSERT_TRUE(performance.pose(pose));
  EXPECT_NEAR(pose.root.x(), 0.15f, 1e-4f);
  performance.advance(0.25 / 30.0); // between frames
  ASSERT_TRUE(performance.pose(pose));
  EXPECT_NEAR(pose.root.x(), 0.1525f, 1e-4f);

  performance.advance(5.0); // past the end: held
  EXPECT_TRUE(performance.waiting());
  ASSERT_TRUE(performance.pose(pose));
  EXPECT_NEAR(pose.root.x(), 0.30f, 1e-4f);
  const PhBvhTake last = performance.last();
  ASSERT_EQ(last.frameCount(), 1u);
  EXPECT_NEAR(last.positions[0][0].x(), 0.30f, 1e-4f);

  // The next part starts where the last frame is; its first frame is that.
  performance.append(walkingTake(s, 31, 0.30f), true);
  EXPECT_FALSE(performance.waiting());
  EXPECT_NEAR(performance.ahead(), 1.0, 1e-9);
  performance.advance(1.0 / 30.0);
  ASSERT_TRUE(performance.pose(pose));
  EXPECT_NEAR(pose.root.x(), 0.31f, 1e-4f);

  performance.clear();
  EXPECT_TRUE(performance.empty());
}

// A part generated from where another ends, put back there, goes on from it:
// the root does not jump, and faces on.
TEST(PhKimodoRuntimeTest, PartsContinue) {
  const char *motion = std::getenv("KIMODO_TEST_MOTION_MODEL");
  const char *text = std::getenv("KIMODO_TEST_TEXT_ENCODER");
  if (!motion || !text)
    GTEST_SKIP() << "KIMODO_TEST_MOTION_MODEL / KIMODO_TEST_TEXT_ENCODER unset";
  PhFilePath::setCacheRoot(std::filesystem::temp_directory_path() /
                           "PhantomKimodoTest" / "cache");
  PhKimodoConfig config;
  config.motionModel = motion;
  config.textEncoder = text;
  config.diffusionSteps = 10;
  PhKimodoRuntime runtime;

  PhKimodoRequest first;
  first.seed = 11;
  first.segments = {{"a person walks forward and turns left", 3.0}};
  const PhKimodoResult a = runtime.generate(config, first);
  ASSERT_TRUE(a.error.empty()) << a.error;

  PhKimodoPerformance performance;
  performance.append(a.take, false);
  const PhBvhTake base = performance.last();
  PhKimodoPlacement placement;
  PhKimodoRequest next;
  next.seed = 12;
  next.segments = {{"a person walks forward", 2.0}};
  next.constraints = {phKimodoPoseConstraint(
      base, 0, 0.0, PhKimodoConstraintKind::FullBody, true, &placement)};
  PhKimodoResult b = runtime.generate(config, next);
  ASSERT_TRUE(b.error.empty()) << b.error;
  phKimodoPlace(b.take, placement);

  const PhVector3f end = base.positions[0][0];
  const PhVector3f start = b.take.positions[0][0];
  EXPECT_LT((PhVector3f(end.x() - start.x(), 0, end.z() - start.z())).norm(),
            0.1f)
      << "end " << end.transpose() << ", start " << start.transpose();
  // Walking on: the next part heads away from where the first ended, the
  // way the first was going.
  const PhVector3f lastStep = a.take.positions[a.take.frameCount() - 1][0] -
                              a.take.positions[a.take.frameCount() - 16][0];
  const PhVector3f nextStep = b.take.positions[15][0] - start;
  EXPECT_GT(lastStep.x() * nextStep.x() + lastStep.z() * nextStep.z(), 0.0f)
      << "last " << lastStep.transpose() << ", next " << nextStep.transpose();
}

// Generates held to constraints, with real weights (as GeneratesWithWeights):
// the root reaches a waypoint, and a motion continued from another's last
// pose starts in it.
TEST(PhKimodoRuntimeTest, ConstraintsHold) {
  const char *motion = std::getenv("KIMODO_TEST_MOTION_MODEL");
  const char *text = std::getenv("KIMODO_TEST_TEXT_ENCODER");
  if (!motion || !text)
    GTEST_SKIP() << "KIMODO_TEST_MOTION_MODEL / KIMODO_TEST_TEXT_ENCODER unset";
  PhFilePath::setCacheRoot(std::filesystem::temp_directory_path() /
                           "PhantomKimodoTest" / "cache");
  PhKimodoConfig config;
  config.motionModel = motion;
  config.textEncoder = text;
  config.diffusionSteps = 10;
  PhKimodoRuntime runtime;

  // Walk to (1.0, -2.5): forward is -Z here.
  PhKimodoRequest walk;
  walk.seed = 3;
  walk.segments = {{"a person walks forward", 3.0}};
  PhKimodoConstraint goal;
  goal.kind = PhKimodoConstraintKind::Root2d;
  goal.seconds = 3.0;
  goal.root = PhVector3f(1.0f, 0.0f, -2.5f);
  walk.constraints = {goal};
  const PhKimodoResult walked = runtime.generate(config, walk);
  ASSERT_TRUE(walked.error.empty()) << walked.error;
  ASSERT_EQ(walked.take.frameCount(), 90u);
  // Near the goal -- the hips, not the smoothed root the model is held by,
  // and still walking -- and far nearer than the same walk let free.
  const auto off = [&](const PhKimodoResult &r) {
    const PhVector3f end = r.take.positions[89][0];
    return std::hypot(end.x() - goal.root.x(), end.z() - goal.root.z());
  };
  PhKimodoRequest free = walk;
  free.constraints.clear();
  const PhKimodoResult wandered = runtime.generate(config, free);
  ASSERT_TRUE(wandered.error.empty()) << wandered.error;
  EXPECT_LT(off(walked), 0.5f) << walked.take.positions[89][0].transpose();
  EXPECT_LT(off(walked), off(wandered) / 2)
      << "free: " << wandered.take.positions[89][0].transpose();

  // Continue from where the walk ends, made canonical.
  PhKimodoRequest wave;
  wave.seed = 4;
  wave.segments = {{"a person waves with the right hand", 2.0}};
  wave.constraints = {phKimodoPoseConstraint(
      walked.take, 89, 0.0, PhKimodoConstraintKind::FullBody, true)};
  const PhKimodoResult waved = runtime.generate(config, wave);
  ASSERT_TRUE(waved.error.empty()) << waved.error;
  const PhVector3f start = waved.take.positions[0][0];
  EXPECT_NEAR(start.x(), 0.0f, 0.1f);
  EXPECT_NEAR(start.z(), 0.0f, 0.1f);
  EXPECT_NEAR(start.y(), wave.constraints[0].root.y(), 0.05f);
  // The limbs where they were: a full-body keyframe holds joint positions.
  const auto where = [&](const std::vector<PhQuaternionf> &rotations,
                         const PhVector3f &root, std::string_view name) {
    const PhBvhTake &t = waved.take;
    std::vector<PhQuaternionf> global(t.joints.size());
    std::vector<PhVector3f> at(t.joints.size());
    for (size_t j = 0; j < t.joints.size(); ++j) {
      const int parent = t.joints[j].parent;
      global[j] = parent < 0 ? rotations[j] : global[parent] * rotations[j];
      at[j] =
          parent < 0 ? root : at[parent] + global[parent] * t.joints[j].offset;
    }
    return at[static_cast<size_t>(jointNamed(t, name))];
  };
  for (const char *joint : {"leftFoot", "rightFoot", "leftHand", "rightHand"}) {
    const PhVector3f wanted =
        where(wave.constraints[0].rotations, wave.constraints[0].root, joint);
    const PhVector3f got = where(waved.take.rotations[0], start, joint);
    EXPECT_LT((wanted - got).norm(), 0.1f)
        << joint << ": wanted " << wanted.transpose() << ", got "
        << got.transpose();
  }

  // Several parts with constraints: not yet.
  wave.segments.push_back({"the person sits down", 2.0});
  EXPECT_FALSE(runtime.generate(config, wave).error.empty());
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
