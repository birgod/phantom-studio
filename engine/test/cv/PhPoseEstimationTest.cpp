#include "cv/PhPoseEstimation.hpp"

#include "PhEngine.hpp"
#include "codec/PhCodecs.hpp"
#include "core/PhImage.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "kinematics/PhHumanoid.hpp"
#include "ml/PhMlBackend.hpp"
#include "ml/PhTensor.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeChain.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "resource/cv/PhBodyTrackerResource.hpp"
#include "resource/device/PhWebCameraResource.hpp"
#include "resource/ml/PhModelResource.hpp"
#include <serialization/PhArchive.hpp>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
#include <thread>

#include <Eigen/Geometry>
#include <gtest/gtest.h>

namespace {

using Vec3 = Eigen::Vector3f;
constexpr float kPi = std::numbers::pi_v<float>;

std::shared_ptr<PhTensor> tensor(std::vector<int64_t> shape,
                                 std::vector<float> values) {
  auto t = PhTensor::zeros(shape);
  std::copy(values.begin(), values.end(), t->floatData());
  return t;
}

// A person's COCO keypoints in 3D, standing on the floor facing -z (towards a
// camera on +z... looking back at it), left at +x; the left arm turned by
// `arm` about the shoulder, the whole body by `turn` about the vertical.
std::vector<PhKeypoint3d>
person(const Eigen::Matrix3f &arm = Eigen::Matrix3f::Identity(),
       float turn = 0.0f) {
  std::vector<Vec3> at(17, Vec3::Zero());
  at[0] = {0, 1.62f, -0.08f}; // nose
  at[3] = {0.07f, 1.6f, 0};   // left ear
  at[4] = {-0.07f, 1.6f, 0};  // right ear
  at[5] = {0.18f, 1.45f, 0};  // left shoulder
  at[6] = {-0.18f, 1.45f, 0};
  at[7] = {0.18f, 1.17f, 0}; // elbows, arms down
  at[8] = {-0.18f, 1.17f, 0};
  at[9] = {0.18f, 0.92f, 0}; // wrists
  at[10] = {-0.18f, 0.92f, 0};
  at[11] = {0.11f, 0.95f, 0}; // hips
  at[12] = {-0.11f, 0.95f, 0};
  at[13] = {0.11f, 0.53f, 0}; // knees
  at[14] = {-0.11f, 0.53f, 0};
  at[15] = {0.11f, 0.1f, 0}; // ankles
  at[16] = {-0.11f, 0.1f, 0};
  for (int k : {7, 9})
    at[k] = at[5] + arm * (at[k] - at[5]);
  const Eigen::Matrix3f round =
      Eigen::AngleAxisf(turn, Vec3::UnitY()).toRotationMatrix();
  std::vector<PhKeypoint3d> out(17);
  for (int k = 0; k < 17; ++k) {
    out[k].position = PhVector3f(Vec3(round * at[k]));
    out[k].confidence = (k == 1 || k == 2) ? 0.0f : 0.9f;
  }
  return out;
}

// The humanoid pose of a Skeleton frame, as a retarget reads it.
PhHumanoidPose poseOf(const PhSkeletonFrame &frame) {
  PhHumanoidPose pose;
  for (size_t j = 0; j < frame.joints->size(); ++j) {
    const auto bone = phHumanoidBoneFromName((*frame.joints)[j].name);
    if (!bone)
      continue;
    auto &b = pose[*bone];
    b.present = true;
    b.rest.position = PhVector3d(Eigen::Vector3d(
        (*frame.joints)[j].restPosition.toEigen().cast<double>()));
    b.now.position = PhVector3d(
        Eigen::Vector3d(frame.positions[j].toEigen().cast<double>()));
    b.hasRotation = false;
    b.confidence = frame.confidence[j];
  }
  return pose;
}

std::filesystem::path env(const char *name) {
  const char *value = std::getenv(name);
  return value && *value ? std::filesystem::path(value)
                         : std::filesystem::path();
}

} // namespace

// A keypoint at the picture's edge or past it is a guess at a part out of
// view, not that part: left unseen.
TEST(PhPoseEstimation, KeypointsAtThePicturesEdgeAreNotSeen) {
  std::vector<PhKeypoint2d> k = {{320, 240, 0.9f}, {1, 240, 0.9f},
                                 {320, 2, 0.9f},   {-30, 100, 0.9f},
                                 {638, 240, 0.9f}, {320, 470, 0.9f}};
  phDropKeypointsAtEdge(k, 640, 480);
  EXPECT_FLOAT_EQ(k[0].score, 0.9f);
  for (size_t i = 1; i < 5; ++i)
    EXPECT_EQ(k[i].score, 0.0f) << i;
  EXPECT_FLOAT_EQ(k[5].score, 0.9f) << "7 px in is in view";
}

TEST(PhPoseEstimation, ReadsAModelsPictureSizeWhicheverWayItIsLaidOut) {
  // RTMPose and the detector: [1, 3, H, W].
  EXPECT_EQ(phPictureInputSize({1, 3, 256, 192}), (std::pair{192, 256}));
  EXPECT_FALSE(phPictureInputIsNhwc({1, 3, 256, 192}));
  // BlazePose: [1, H, W, 3]. (Read as the other, it was 3 pixels wide.)
  EXPECT_EQ(phPictureInputSize({1, 256, 256, 3}), (std::pair{256, 256}));
  EXPECT_TRUE(phPictureInputIsNhwc({1, 256, 256, 3}));
  EXPECT_EQ(phPictureInputSize({1, 4}), (std::pair{0, 0}));
}

TEST(PhPoseEstimation, LetterboxesThePictureAsTheDetectorWasTrained) {
  PhImage picture(4, 2, PhPixelFormat::RGB8);
  for (int i = 0; i < 8; ++i) {
    picture.data()[i * 3] = 10; // r
    picture.data()[i * 3 + 1] = 20;
    picture.data()[i * 3 + 2] = 30; // b
  }
  float scale = 0.0f;
  auto input = phDetectorInput(picture, 8, scale);
  ASSERT_NE(input, nullptr);
  EXPECT_EQ(input->shape(), (std::vector<int64_t>{1, 3, 8, 8}));
  EXPECT_FLOAT_EQ(scale, 2.0f);
  const float *d = input->floatData();
  // Blue first, at the top left; the rest of the square is 114.
  EXPECT_FLOAT_EQ(d[0], 30.0f);
  EXPECT_FLOAT_EQ(d[64], 20.0f);
  EXPECT_FLOAT_EQ(d[128], 10.0f);
  EXPECT_FLOAT_EQ(d[7 * 8 + 0], 114.0f); // below the picture
}

TEST(PhPoseEstimation, ReadsThePeopleTheDetectorFound) {
  PhTensorMap outputs;
  outputs["dets"] = tensor({1, 3, 5}, {10, 20, 30, 40, 0.5f, //
                                       0, 0, 8, 8, 0.9f,     //
                                       2, 2, 4, 4, 0.1f});
  auto labels = PhTensor::zeros({1, 3}, PhTensorDType::Int64);
  reinterpret_cast<int64_t *>(labels->data())[0] = 0;
  reinterpret_cast<int64_t *>(labels->data())[1] = 0;
  reinterpret_cast<int64_t *>(labels->data())[2] = 0;
  outputs["labels"] = labels;
  const auto people = phDetectorPeople(outputs, 2.0f);
  ASSERT_EQ(people.size(), 2u);
  EXPECT_FLOAT_EQ(people[0].score, 0.9f);
  EXPECT_FLOAT_EQ(people[1].x1, 5.0f);
  EXPECT_FLOAT_EQ(people[1].y2, 20.0f);
}

TEST(PhPoseEstimation, CutsTheModelsAspectAndReadsSimccBack) {
  const PhPoseCrop crop = phPoseCropOf({100, 100, 160, 300, 1}, 192, 256);
  EXPECT_FLOAT_EQ(crop.centerX, 130.0f);
  EXPECT_FLOAT_EQ(crop.height, 250.0f);
  EXPECT_FLOAT_EQ(crop.width, 250.0f * 192.0f / 256.0f);
  // One keypoint at the model's (96, 64): the crop's centre, a quarter up.
  std::vector<float> x(384, 0.0f), y(512, 0.0f);
  x[192] = 0.8f;
  y[128] = 0.6f;
  PhTensorMap outputs{{"simcc_x", tensor({1, 1, 384}, x)},
                      {"simcc_y", tensor({1, 1, 512}, y)}};
  const auto keypoints = phPoseKeypoints(outputs, crop, 192, 256);
  ASSERT_EQ(keypoints.size(), 1u);
  EXPECT_FLOAT_EQ(keypoints[0].x, 130.0f);
  EXPECT_FLOAT_EQ(keypoints[0].y, 200.0f - 0.25f * 250.0f);
  EXPECT_FLOAT_EQ(keypoints[0].score, 0.6f);
}

TEST(PhPoseEstimation, FollowsThePersonWhereTheirKeypointsWere) {
  std::vector<PhKeypoint2d> keypoints(17, {0, 0, 0.1f});
  // Eight sure ones spanning 100..200 across and 50..250 down.
  const float at[8][2] = {{100, 50},  {200, 50},  {100, 250}, {200, 250},
                          {150, 100}, {150, 150}, {120, 200}, {180, 200}};
  for (int i = 0; i < 8; ++i)
    keypoints[i] = {at[i][0], at[i][1], 0.9f};
  const auto box = phPersonBoxFromKeypoints(keypoints);
  ASSERT_TRUE(box);
  EXPECT_FLOAT_EQ(box->x1, 150.0f - 60.0f);
  EXPECT_FLOAT_EQ(box->y2, 150.0f + 120.0f);
  EXPECT_FLOAT_EQ(box->score, 0.9f);
  // Seven are not enough: the person is lost.
  keypoints[7].score = 0.1f;
  EXPECT_FALSE(phPersonBoxFromKeypoints(keypoints));
}

TEST(PhPoseEstimation, LiftsAKeypointOntoTheFloorFromTheCamera) {
  PhDepthFrame frame;
  auto depth = std::make_shared<PhImage>(64, 48, PhPixelFormat::R32F);
  float *metres = reinterpret_cast<float *>(depth->data());
  std::fill(metres, metres + 64 * 48, 3.0f);
  // A near thing at the centre: the body, in front of a wall at 3 m.
  for (int y = 22; y < 27; ++y)
    for (int x = 30; x < 35; ++x)
      metres[y * 64 + x] = 2.0f;
  frame.depth = depth;
  frame.intrinsics = PhCameraIntrinsics::fromFovY(64, 48, kPi / 2.0f);
  const PhKeypoint2d centre{frame.intrinsics.cx, frame.intrinsics.cy, 0.9f};
  const PhKeypoint2d unsure{10, 10, 0.1f};
  PhCameraPlacement camera{1.5f, 0.0f};
  auto lifted = phLiftKeypoints(std::vector{centre, unsure}, frame, camera);
  ASSERT_EQ(lifted.size(), 2u);
  EXPECT_LT((lifted[0].position.toEigen() - Vec3(0, 1.5f, 2.0f)).norm(), 1e-4f);
  EXPECT_FLOAT_EQ(lifted[0].confidence, 0.9f);
  EXPECT_EQ(lifted[1].confidence, 0.0f);
  // Pitched down a quarter turn: straight ahead is straight down.
  camera.tilt = kPi / 2.0f;
  lifted = phLiftKeypoints(std::vector{centre}, frame, camera);
  EXPECT_LT((lifted[0].position.toEigen() - Vec3(0, -0.5f, 0)).norm(), 1e-4f);
}

TEST(PhPoseEstimation, ABodyFromKeypointsAimsTheBonesAndTurnsWithTheBody) {
  PhBodyLengths lengths;
  const auto still = person();
  phMeasureBody(still, lengths, 1.0f);
  EXPECT_NEAR(lengths.upperArm, 0.28f, 1e-5f);
  EXPECT_NEAR(lengths.shoulderWidth, 0.36f, 1e-5f);
  const auto rest = phBodyRest(lengths);

  // The left arm raised out to the side (a T), the body turned a quarter.
  const Eigen::Matrix3f out =
      Eigen::AngleAxisf(kPi / 2.0f, Vec3::UnitZ()).toRotationMatrix();
  const auto frame = phBodyFromKeypoints(person(out, kPi / 2.0f), rest);
  ASSERT_EQ(frame.joints->size(), 16u);
  EXPECT_TRUE(frame.rotations.empty());
  PhHumanoidPose source = poseOf(frame);
  phHumanoidSwingFromPositions(source);
  // The hips turned the quarter with the body (yaw from the legs across).
  const Eigen::Quaterniond hips =
      source[PhHumanoidBone::Hips].now.rotation.toEigen();
  const Eigen::Vector3d forward = hips * Eigen::Vector3d(0, 0, -1);
  EXPECT_LT((forward - Eigen::Vector3d(-1, 0, 0)).norm(), 1e-4);
  // The arm points where the keypoints say: out from the shoulder, turned.
  const auto &upper = source[PhHumanoidBone::LeftUpperArm];
  const auto &lower = source[PhHumanoidBone::LeftLowerArm];
  const Eigen::Vector3d seen =
      (lower.now.position.toEigen() - upper.now.position.toEigen())
          .normalized();
  const Eigen::Vector3d aimed =
      (upper.now.rotation.toEigen() * upper.rest.rotation.toEigen().inverse()) *
      (lower.rest.position.toEigen() - upper.rest.position.toEigen())
          .normalized();
  EXPECT_LT((seen - aimed).norm(), 1e-4);
}

// From the chest up (someone at a desk): the hips are not taken from the one
// hip guessed at the picture's edge, and the trunk still turns as the
// shoulders do.
TEST(PhPoseEstimation, WithTheHipsOutOfViewTheTrunkTurnsWithTheShoulders) {
  PhBodyLengths lengths;
  phMeasureBody(person(), lengths, 1.0f);
  const auto rest = phBodyRest(lengths);
  auto points = person(Eigen::Matrix3f::Identity(), kPi / 2.0f);
  for (int k = 12; k < 17; ++k) // all but the left hip
    points[k].confidence = 0.0f;
  PhHumanoidPose source = poseOf(phBodyFromKeypoints(points, rest));
  EXPECT_EQ(source[PhHumanoidBone::Hips].confidence, 0.0f);
  phHumanoidSwingFromPositions(source);
  const auto &spine = source[PhHumanoidBone::Spine];
  EXPECT_GT(spine.confidence, 0.0f);
  const Eigen::Vector3d forward =
      (spine.now.rotation.toEigen() * spine.rest.rotation.toEigen().inverse()) *
      Eigen::Vector3d(0, 0, -1);
  EXPECT_LT((forward - Eigen::Vector3d(-1, 0, 0)).norm(), 1e-4);
}

TEST(PhPoseEstimation, TheHeadLooksAndTheHandsTurnAsTheirPointsDo) {
  // Which parts each model gives.
  EXPECT_EQ(phBodyPartsOf(phCocoLayout(), 17),
            (PhBodyParts{false, true, false}));
  EXPECT_EQ(phBodyPartsOf(phHalpeLayout(), 26),
            (PhBodyParts{true, true, false}));
  EXPECT_EQ(phBodyPartsOf(phBlazePoseLayout(), 33),
            (PhBodyParts{true, true, true}));

  // BlazePose's points where the rest puts its joints: the ears either side
  // of the head, the eyes and knuckles where the rest has them.
  const PhBodyLengths lengths;
  const auto rest = phBodyRest(lengths, PhBodyParts{true, true, true});
  ASSERT_EQ(rest->size(), 24u);
  const auto restAt = [&](std::string_view name) {
    for (const auto &joint : *rest)
      if (joint.name == name)
        return Vec3(joint.restPosition.toEigen());
    ADD_FAILURE() << name;
    return Vec3(Vec3::Zero());
  };
  std::vector<Vec3> at(33, Vec3::Zero());
  const Vec3 head = restAt("head");
  at[0] = head + Vec3(0, -0.02f, -0.1f);
  at[2] = restAt("leftEye");
  at[5] = restAt("rightEye");
  at[7] = head + Vec3(0.07f, 0, 0);
  at[8] = head - Vec3(0.07f, 0, 0);
  for (auto [k, name] :
       {std::pair{11, "leftUpperArm"}, std::pair{12, "rightUpperArm"},
        std::pair{13, "leftLowerArm"}, std::pair{14, "rightLowerArm"},
        std::pair{15, "leftHand"}, std::pair{16, "rightHand"},
        std::pair{17, "leftLittleProximal"},
        std::pair{18, "rightLittleProximal"},
        std::pair{19, "leftIndexProximal"}, std::pair{20, "rightIndexProximal"},
        std::pair{23, "leftUpperLeg"}, std::pair{24, "rightUpperLeg"},
        std::pair{25, "leftLowerLeg"}, std::pair{26, "rightLowerLeg"},
        std::pair{27, "leftFoot"}, std::pair{28, "rightFoot"},
        std::pair{31, "leftToes"}, std::pair{32, "rightToes"}})
    at[k] = restAt(name);

  // The head looks left and down and tips; the left hand rolls palm up and
  // bends at the wrist.
  const Eigen::Quaternionf look(Eigen::AngleAxisf(0.6f, Vec3::UnitY()) *
                                Eigen::AngleAxisf(-0.3f, Vec3::UnitX()) *
                                Eigen::AngleAxisf(0.2f, Vec3::UnitZ()));
  const Eigen::Quaternionf roll(Eigen::AngleAxisf(0.4f, Vec3::UnitZ()) *
                                Eigen::AngleAxisf(-1.4f, Vec3::UnitX()));
  for (int k : {0, 2, 5, 7, 8})
    at[k] = head + look * (at[k] - head);
  for (int k : {17, 19})
    at[k] = at[15] + roll * (at[k] - at[15]);
  std::vector<PhKeypoint3d> points(33);
  for (int k = 0; k < 33; ++k)
    points[k] = {PhVector3f(at[k]), 0.9f};

  const auto frame = phBodyFromKeypoints(points, rest, phBlazePoseLayout());
  PhHumanoidPose pose = poseOf(frame);
  phHumanoidSwingFromPositions(pose);
  const auto turnOf = [&](PhHumanoidBone b) {
    return Eigen::Quaternionf((pose[b].now.rotation.toEigen() *
                               pose[b].rest.rotation.toEigen().inverse())
                                  .cast<float>());
  };
  EXPECT_GT(std::abs(turnOf(PhHumanoidBone::Head).dot(look)), 1.0f - 1e-6f);
  EXPECT_GT(std::abs(turnOf(PhHumanoidBone::LeftHand).dot(roll)), 1.0f - 1e-6f);
  // The other hand, its knuckles where they were, did not turn.
  EXPECT_GT(std::abs(turnOf(PhHumanoidBone::RightHand).w()), 1.0f - 1e-6f);

  // Without both ears the head is the nose, from which the eyes say nothing:
  // they are not followed, and the head turns with the neck.
  points[8].confidence = 0.0f;
  const auto oneEar = phBodyFromKeypoints(points, rest, phBlazePoseLayout());
  pose = poseOf(oneEar);
  EXPECT_EQ(pose[PhHumanoidBone::LeftEye].confidence, 0.0f);
  phHumanoidSwingFromPositions(pose);
  EXPECT_GT(
      std::abs(turnOf(PhHumanoidBone::Head).dot(turnOf(PhHumanoidBone::Neck))),
      1.0f - 1e-6f);

  // A model's face is as it places it: learnt in the trunk's frame, the body
  // facing any way. This one's eyes are higher and nearer the ears.
  std::vector<PhKeypoint3d> flat(33);
  const Eigen::Matrix3f round =
      Eigen::AngleAxisf(0.7f, Vec3::UnitY()).toRotationMatrix();
  for (int k = 0; k < 33; ++k) {
    Vec3 p = at[k];
    if (k == 2 || k == 5)
      p = restAt(k == 2 ? "leftEye" : "rightEye") + Vec3(0, 0.03f, 0.05f);
    else if (k == 0 || k == 7 || k == 8 || k == 17 || k == 19)
      p = k == 7   ? Vec3(head + Vec3(0.08f, 0, 0))
          : k == 8 ? Vec3(head - Vec3(0.08f, 0, 0))
          : k == 0
              ? Vec3(head + Vec3(0, -0.02f, -0.1f))
              : restAt(k == 17 ? "leftLittleProximal" : "leftIndexProximal");
    flat[k] = {PhVector3f(Vec3(round * p)), 0.9f};
  }
  PhBodyLengths learnt;
  phMeasureBody(flat, learnt, 1.0f, phBlazePoseLayout());
  EXPECT_NEAR(learnt.earWidth, 0.16f, 1e-5f);
  EXPECT_NEAR(learnt.eyesUp, lengths.eyesUp + 0.03f, 1e-5f);
  EXPECT_NEAR(learnt.eyesForward, lengths.eyesForward - 0.05f, 1e-5f);
  // Standing so, its head is not turned.
  const auto own = phBodyRest(learnt, PhBodyParts{true, true, true});
  pose = poseOf(phBodyFromKeypoints(flat, own, phBlazePoseLayout()));
  phHumanoidSwingFromPositions(pose);
  EXPECT_GT(
      std::abs(turnOf(PhHumanoidBone::Head).dot(turnOf(PhHumanoidBone::Neck))),
      1.0f - 1e-5f);
}

TEST(PhPoseEstimation, BlazePosesSquareTurnsWithTheBody) {
  PhLandmarks landmarks;
  landmarks.image.resize(39);
  // The hips' middle at (100, 200), the body's scale point straight up.
  landmarks.image[33] = {100, 200, 1};
  landmarks.image[34] = {100, 120, 1};
  auto roi = phLandmarkRoiOfLandmarks(landmarks);
  ASSERT_TRUE(roi);
  EXPECT_FLOAT_EQ(roi->centerX, 100.0f);
  EXPECT_FLOAT_EQ(roi->size, 2.0f * 80.0f * 1.25f);
  EXPECT_NEAR(roi->rotation, 0.0f, 1e-6f);
  // Leaning to the picture's right: turned the other way round.
  landmarks.image[34] = {180, 200, 1};
  roi = phLandmarkRoiOfLandmarks(landmarks);
  ASSERT_TRUE(roi);
  EXPECT_NEAR(roi->rotation, kPi / 2.0f, 1e-6f);
}

TEST(PhPoseEstimation, ReadsBlazePosesLandmarksBackIntoThePicture) {
  // One landmark at the square's (192, 128): right of its centre by a quarter.
  std::vector<float> landmarks(195, 0.0f), world(117, 0.0f);
  landmarks[0] = 192.0f;
  landmarks[1] = 128.0f;
  landmarks[3] = 10.0f; // visible
  world[0] = 0.1f;      // 10 cm along the square's x
  world[1] = 0.2f;      // 20 cm down it
  world[2] = -0.3f;     // 30 cm towards the camera
  PhTensorMap outputs{{"Identity", tensor({1, 195}, landmarks)},
                      {"Identity_1", tensor({1, 1}, {0.9f})},
                      {"Identity_4", tensor({1, 117}, world)}};
  // A square of 512 px turned a quarter about (300, 400).
  const PhPoseRoi roi{300, 400, 512, kPi / 2.0f};
  const PhLandmarks read = phReadLandmarks(outputs, roi, 256);
  EXPECT_FLOAT_EQ(read.presence, 0.9f);
  ASSERT_EQ(read.image.size(), 39u);
  // 128 px right in the square is 128 px down the picture, turned a quarter.
  EXPECT_NEAR(read.image[0].x, 300.0f, 1e-3f);
  EXPECT_NEAR(read.image[0].y, 400.0f + 128.0f, 1e-3f);
  EXPECT_GT(read.image[0].score, 0.99f);
  // Turned back the same way, then y up: x along the picture's down is -y up.
  EXPECT_LT((read.world[0].toEigen() - Vec3(-0.2f, -0.1f, -0.3f)).norm(),
            1e-6f);
}

TEST(PhPoseEstimation, PutsABlazePoseBodyAsFarAwayAsItsSizeSays) {
  // A body 3 m in front of a camera 1.2 m up: its metric shape, and where a
  // pinhole camera sees it.
  const auto k = PhCameraIntrinsics::fromFovY(640, 480, kPi / 3.0f);
  PhLandmarks landmarks;
  landmarks.presence = 1.0f;
  landmarks.image.resize(39);
  landmarks.world.resize(39, PhVector3f::Zero());
  const auto put = [&](int i, Vec3 metres) {
    landmarks.world[i] = PhVector3f(metres);
    // Optical: the hips 0.25 m below the camera, 3 m ahead.
    const Vec3 optical(metres.x(), 0.25f - metres.y(), 3.0f + metres.z());
    const PhVector2f pixel = k.project(PhVector3f(optical));
    landmarks.image[i] = {pixel.x(), pixel.y(), 1.0f};
  };
  for (int side : {0, 1}) {
    const float x = side == 0 ? 0.11f : -0.11f;
    put(11 + side, {x + 0.07f * (side ? -1 : 1), 0.5f, 0});  // shoulders
    put(13 + side, {x + 0.07f * (side ? -1 : 1), 0.22f, 0}); // elbows
    put(15 + side, {x + 0.07f * (side ? -1 : 1), -0.02f, 0});
    put(23 + side, {x, 0, 0});          // hips
    put(25 + side, {x, -0.42f, 0.02f}); // knees
    put(27 + side, {x, -0.84f, 0});     // ankles
  }
  const auto placed =
      phPlaceLandmarks(landmarks, k, 640, 480, PhCameraPlacement{1.2f, 0.0f});
  ASSERT_EQ(placed.size(), 33u);
  // The left hip: 11 cm to the right, 0.95 m up, 3 m away.
  EXPECT_LT((placed[23].position.toEigen() - Vec3(0.11f, 0.95f, 3.0f)).norm(),
            1e-3f);
  EXPECT_LT((placed[27].position.toEigen() - Vec3(0.11f, 0.11f, 3.0f)).norm(),
            1e-3f);
  EXPECT_EQ(placed[0].confidence, 0.0f); // the nose was never seen
}

// The models on a picture, against what the same steps in Python with
// onnxruntime and OpenCV found (scratch/ref/pose_ref.py). Set
// PHANTOM_POSE_DETECTOR, PHANTOM_POSE_MODEL (end2end.onnx files),
// PHANTOM_POSE_IMAGE and PHANTOM_POSE_REFERENCE (its JSON).
TEST(PhPoseEstimation, TheModelsFindTheKeypointsTheReferenceFound) {
  const auto detectorPath = env("PHANTOM_POSE_DETECTOR");
  const auto posePath = env("PHANTOM_POSE_MODEL");
  const auto imagePath = env("PHANTOM_POSE_IMAGE");
  const auto referencePath = env("PHANTOM_POSE_REFERENCE");
  if (detectorPath.empty() || posePath.empty() || imagePath.empty() ||
      referencePath.empty())
    GTEST_SKIP() << "PHANTOM_POSE_* are not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhModelDesc desc;
  desc.path = detectorPath.string();
  auto detector = phCreateMlSession(desc);
  desc.path = posePath.string();
  auto pose = phCreateMlSession(desc);
  ASSERT_TRUE(detector && pose) << "an ONNX backend is needed";
  ASSERT_FALSE(detector->inputSpecs().empty())
      << "no ML backend reads .onnx (turn on PH_ENABLE_ONNXRUNTIME)";
  ASSERT_EQ(detector->inputSpecs()[0].shape.size(), 4u);

  PhImage picture;
  PhReadImage(imagePath.string(), picture);
  ASSERT_TRUE(picture.isValid());
  float scale = 0.0f;
  const int size = static_cast<int>(detector->inputSpecs()[0].shape[2]);
  auto found =
      detector->run({{"input", phDetectorInput(picture, size, scale)}});
  const auto people = phDetectorPeople(found, scale);
  ASSERT_FALSE(people.empty());

  const auto reference = PhArchive::fromJson(std::string(
      std::istreambuf_iterator<char>(std::ifstream(referencePath).rdbuf()),
      {}));
  const auto &box = reference["box"];
  EXPECT_NEAR(people[0].x1, box[0].as<float>(), 2.0f);
  EXPECT_NEAR(people[0].y1, box[1].as<float>(), 2.0f);
  EXPECT_NEAR(people[0].x2, box[2].as<float>(), 2.0f);
  EXPECT_NEAR(people[0].y2, box[3].as<float>(), 2.0f);

  const PhPoseCrop crop = phPoseCropOf(people[0], 192, 256);
  auto out = pose->run({{"input", phPoseInput(picture, crop, 192, 256)}});
  const auto keypoints = phPoseKeypoints(out, crop, 192, 256);
  const auto &expected = reference["keypoints"];
  ASSERT_EQ(keypoints.size(), expected.size());
  const float pixel = crop.width / 192.0f; // one model pixel in the picture
  int close = 0;
  for (size_t k = 0; k < keypoints.size(); ++k) {
    const float dx = keypoints[k].x - expected[k][0].as<float>();
    const float dy = keypoints[k].y - expected[k][1].as<float>();
    // Within a model pixel; a resampling step apart may move a peak by one.
    if (std::hypot(dx, dy) <= 1.5f * pixel)
      ++close;
    EXPECT_LT(std::hypot(dx, dy), 4.0f * pixel) << "keypoint " << k;
  }
  EXPECT_GE(close, static_cast<int>(keypoints.size()) - 2);
  PhEngine::instance().finalize();
}

// BlazePose on a picture against the Python reference (scratch
// ref/blaze_ref.py): set PHANTOM_POSE_DETECTOR, PHANTOM_BLAZEPOSE_MODEL,
// PHANTOM_POSE_IMAGE and PHANTOM_BLAZEPOSE_REFERENCE.
TEST(PhPoseEstimation, BlazePoseFindsTheLandmarksTheReferenceFound) {
  const auto detectorPath = env("PHANTOM_POSE_DETECTOR");
  const auto posePath = env("PHANTOM_BLAZEPOSE_MODEL");
  const auto imagePath = env("PHANTOM_POSE_IMAGE");
  const auto referencePath = env("PHANTOM_BLAZEPOSE_REFERENCE");
  if (detectorPath.empty() || posePath.empty() || imagePath.empty() ||
      referencePath.empty())
    GTEST_SKIP() << "PHANTOM_BLAZEPOSE_* are not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhModelDesc desc;
  desc.path = posePath.string();
  auto pose = phCreateMlSession(desc);
  ASSERT_TRUE(pose && !pose->inputSpecs().empty());
  PhImage picture;
  PhReadImage(imagePath.string(), picture);
  ASSERT_TRUE(picture.isValid());
  const auto reference = PhArchive::fromJson(std::string(
      std::istreambuf_iterator<char>(std::ifstream(referencePath).rdbuf()),
      {}));
  for (const char *pass : {"first", "second"}) {
    const auto &r = reference[pass]["roi"];
    const PhPoseRoi roi{r[0].as<float>(), r[1].as<float>(), r[2].as<float>(),
                        r[3].as<float>()};
    const auto out = pose->run(
        {{pose->inputSpecs()[0].name, phLandmarkInput(picture, roi, 256)}});
    const PhLandmarks landmarks = phReadLandmarks(out, roi, 256);
    EXPECT_NEAR(landmarks.presence, reference[pass]["presence"].as<float>(),
                0.01f);
    const float pixel = roi.size / 256.0f;
    const auto &image = reference[pass]["landmarks"];
    const auto &world = reference[pass]["world"];
    for (size_t k = 0; k < 33; ++k) {
      EXPECT_LT(std::hypot(landmarks.image[k].x - image[k][0].as<float>(),
                           landmarks.image[k].y - image[k][1].as<float>()),
                2.0f * pixel)
          << pass << " landmark " << k;
      // The reference is in the model's axes (y down); these are y up.
      const Vec3 expected(world[k][0].as<float>(), -world[k][1].as<float>(),
                          world[k][2].as<float>());
      EXPECT_LT((landmarks.world[k].toEigen() - expected).norm(), 0.02f)
          << pass << " world " << k;
    }
    if (std::string(pass) == "first") {
      const auto next = phLandmarkRoiOfLandmarks(landmarks);
      ASSERT_TRUE(next);
      const auto &expectedNext = reference["second"]["roi"];
      EXPECT_NEAR(next->centerX, expectedNext[0].as<float>(), 2.0f * pixel);
      EXPECT_NEAR(next->rotation, expectedNext[3].as<float>(), 0.02f);
    }
  }
  PhEngine::instance().finalize();
}

// A body seen by a webcam alone: set PHANTOM_BODY_TRACKER_WEBCAM=1,
// PHANTOM_POSE_DETECTOR and PHANTOM_BLAZEPOSE_MODEL, and stand in front of it.
TEST(PhBodyTrackerResource, TracksABodyWithAWebcam) {
  const char *webcam = std::getenv("PHANTOM_BODY_TRACKER_WEBCAM");
  const auto detectorPath = env("PHANTOM_POSE_DETECTOR");
  const auto posePath = env("PHANTOM_BLAZEPOSE_MODEL");
  if (!webcam || !*webcam || detectorPath.empty() || posePath.empty())
    GTEST_SKIP() << "PHANTOM_BODY_TRACKER_WEBCAM / PHANTOM_BLAZEPOSE_* not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  auto camera = std::make_shared<PhWebCameraResource>();
  if (const char *name = std::getenv("PHANTOM_WEBCAM_NAME"))
    camera->setDeviceName(name);
  auto detector = std::make_shared<PhModelResource>();
  detector->loadSource(detectorPath.string());
  auto pose = std::make_shared<PhModelResource>();
  pose->loadSource(posePath.string());
  auto tracker = std::make_shared<PhBodyTrackerResource>();
  tracker->setCamera(PhRef<PhSensorSourceResource>(camera));
  tracker->setDetector(PhRef<PhModelResource>(detector));
  tracker->setPoseModel(PhRef<PhModelResource>(pose));
  tracker->setCameraHeight(0.8f);
  tracker->enable();
  struct Stop {
    std::shared_ptr<PhBodyTrackerResource> tracker;
    ~Stop() {
      tracker->disable();
      PhEngine::instance().finalize();
    }
  } stop{tracker};
  auto body = tracker->find<PhSkeletonSensor>();
  const auto start = std::chrono::steady_clock::now();
  std::shared_ptr<const PhSkeletonFrame> frame;
  while (std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
    frame = body->latest();
    if (frame && !frame->confidence.empty() && frame->confidence[0] > 0.0f &&
        body->frameCount() > 30)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  std::cout << "status: " << tracker->status().message
            << "  rate: " << tracker->rate() << " /s" << std::endl;
  if (const auto snapshot = env("PHANTOM_BODY_TRACKER_SNAPSHOT");
      !snapshot.empty())
    if (auto colour = camera->find<PhCameraSensor>())
      if (auto last = colour->latest(); last && last->image)
        PhWriteImage(snapshot.string(), *last->image);
  ASSERT_NE(frame, nullptr) << tracker->status().message;
  ASSERT_FALSE(frame->confidence.empty());
  ASSERT_GT(frame->confidence[0], 0.0f) << "no one was seen";
  for (size_t j = 0; j < frame->joints->size(); ++j)
    std::cout << (*frame->joints)[j].name << "  " << frame->positions[j].x()
              << " " << frame->positions[j].y() << " "
              << frame->positions[j].z() << "  (" << frame->confidence[j] << ")"
              << std::endl;
}

// A body seen by a RealSense: set PHANTOM_BODY_TRACKER_CAMERA=1 and the two
// model paths, and stand in front of the camera.
TEST(PhBodyTrackerResource, TracksABodyWithARealsense) {
  const char *camera = std::getenv("PHANTOM_BODY_TRACKER_CAMERA");
  const auto detectorPath = env("PHANTOM_POSE_DETECTOR");
  const auto posePath = env("PHANTOM_POSE_MODEL");
  if (!camera || !*camera || detectorPath.empty() || posePath.empty())
    GTEST_SKIP() << "PHANTOM_BODY_TRACKER_CAMERA / PHANTOM_POSE_* not set";
  ASSERT_TRUE(PhEngine::instance().initialize());
  PhTypeInfo *type = PhTypeRegistry::findType("RealsenseDeviceResource");
  ASSERT_NE(type, nullptr) << "the RealSense plugin is not loaded";
  const PhVariant made = type->create();
  auto object = made.objectRef();
  auto *base = static_cast<PhSensorSourceResource *>(PhTypeChain::upcast(
      type, PhTypeRegistry::getType<PhSensorSourceResource>(), object.get()));
  ASSERT_NE(base, nullptr);
  std::shared_ptr<PhSensorSourceResource> realsense(object, base);
  type->findProperty("registerColor")->setValue(object.get(), PhVariant(true));

  auto detector = std::make_shared<PhModelResource>();
  detector->loadSource(detectorPath.string());
  auto pose = std::make_shared<PhModelResource>();
  pose->loadSource(posePath.string());
  auto tracker = std::make_shared<PhBodyTrackerResource>();
  tracker->setCamera(PhRef<PhSensorSourceResource>(realsense));
  tracker->setDetector(PhRef<PhModelResource>(detector));
  tracker->setPoseModel(PhRef<PhModelResource>(pose));
  tracker->enable();
  // Stopped however the test ends: a tracker left running outlives the engine.
  struct Stop {
    std::shared_ptr<PhBodyTrackerResource> tracker;
    ~Stop() {
      tracker->disable();
      PhEngine::instance().finalize();
    }
  } stop{tracker};

  auto body = tracker->find<PhSkeletonSensor>();
  ASSERT_NE(body, nullptr);
  const auto start = std::chrono::steady_clock::now();
  std::shared_ptr<const PhSkeletonFrame> frame;
  while (std::chrono::steady_clock::now() - start < std::chrono::seconds(20)) {
    frame = body->latest();
    if (frame && !frame->confidence.empty() && frame->confidence[0] > 0.0f &&
        body->frameCount() > 30)
      break;
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  std::cout << "status: " << tracker->status().message
            << "  rate: " << tracker->rate() << " /s" << std::endl;
  // What the camera saw, for a person to look at.
  if (const auto snapshot = env("PHANTOM_BODY_TRACKER_SNAPSHOT");
      !snapshot.empty())
    if (auto depth = realsense->find<PhDepthSensor>())
      if (auto last = depth->latest(); last && last->color)
        PhWriteImage(snapshot.string(), *last->color);
  ASSERT_NE(frame, nullptr) << tracker->status().message;
  ASSERT_FALSE(frame->confidence.empty());
  ASSERT_GT(frame->confidence[0], 0.0f) << "no one was seen";
  for (size_t j = 0; j < frame->joints->size(); ++j)
    std::cout << (*frame->joints)[j].name << "  " << frame->positions[j].x()
              << " " << frame->positions[j].y() << " "
              << frame->positions[j].z() << "  (" << frame->confidence[j] << ")"
              << std::endl;
}
