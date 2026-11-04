#pragma once

#include "PhApi.hpp"
#include "PhDepthCamera.hpp"
#include "PhMlTypes.hpp"
#include "PhSensor.hpp"
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

class PhImage;

// Finding a body's keypoints in a picture with exported top-down pose models,
// and lifting them into a Skeleton. Only the arithmetic around the models is
// here -- what goes in, how what comes out is read -- so it runs on whatever
// ML backend loads them (PhMlServer) and knows no camera.
//
// The models are OpenMMLab's as mmdeploy exports them ("end2end.onnx"):
//   a person detector  YOLOX (rtmlib's HumanArt ones): a letterboxed square of
//                      BGR 0..255, padded with 114; out "dets" [1, n, 5]
//                      (x1 y1 x2 y2 score) and "labels" [1, n], NMS done
//   a pose model       RTMPose (SimCC): the person's box widened 1.25 and cut
//                      to the model's aspect, RGB normalised by ImageNet's
//                      mean and std; out "simcc_x" [1, k, w * 2] and
//                      "simcc_y" [1, k, h * 2]
// The keypoints come in COCO's 17 or Halpe's 26 (COCO's and head, neck, hip,
// toes, heels), told apart by their count.

// A picture model's input, [1, 3, H, W] (NCHW: the detector, RTMPose) or
// [1, H, W, 3] (NHWC: BlazePose): which, and its width and height (0, 0 when
// it is neither).
PH_API bool phPictureInputIsNhwc(const std::vector<int64_t> &shape);
PH_API std::pair<int, int>
phPictureInputSize(const std::vector<int64_t> &shape);

struct PhPersonBox {
  float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
  float score = 0.0f;
};

struct PhKeypoint2d {
  float x = 0.0f, y = 0.0f; // pixels of the picture
  float score = 0.0f;       // the model's confidence (not 0..1 strictly)
};

// Keypoints at the picture's edge or outside it left unseen (score 0): a
// model guesses there for a part out of view (a head above the frame), with
// a confidence it might give a part it sees, and what lies at the edge is not
// that part. Within this share of the picture's shorter side of an edge.
constexpr float kPhKeypointEdgeMargin = 0.015f;
PH_API void phDropKeypointsAtEdge(std::span<PhKeypoint2d> keypoints, int width,
                                  int height);

// The detector's input for an RGB8 picture, and the scale it was shrunk by.
PH_API std::shared_ptr<PhTensor> phDetectorInput(const PhImage &rgb, int size,
                                                 float &scale);
// People found, most certain first, in the picture's pixels.
PH_API std::vector<PhPersonBox> phDetectorPeople(const PhTensorMap &outputs,
                                                 float scale,
                                                 float threshold = 0.3f);

// The square of the picture a pose model sees for a box: its centre and size.
struct PhPoseCrop {
  float centerX = 0.0f, centerY = 0.0f;
  float width = 0.0f, height = 0.0f;
};
PH_API PhPoseCrop phPoseCropOf(const PhPersonBox &box, int inputWidth,
                               int inputHeight, float padding = 1.25f);
PH_API std::shared_ptr<PhTensor> phPoseInput(const PhImage &rgb,
                                             const PhPoseCrop &crop,
                                             int inputWidth, int inputHeight);
PH_API std::vector<PhKeypoint2d>
phPoseKeypoints(const PhTensorMap &outputs, const PhPoseCrop &crop,
                int inputWidth, int inputHeight, float splitRatio = 2.0f);

// Where to look for the same person in the next frame, from the keypoints
// found in this one: around those at least `threshold` sure, widened by
// `expansion` (a box of joints is narrower than the body). Nullopt when fewer
// than `minimum` are -- the person is lost, and the detector looks again.
PH_API std::optional<PhPersonBox>
phPersonBoxFromKeypoints(std::span<const PhKeypoint2d> keypoints,
                         float threshold = 0.3f, size_t minimum = 8,
                         float expansion = 1.2f);

// Which keypoint of a model is which point of the body: what the body is
// built from (and what a mirror swaps). -1 for a point the model does not
// give; the toes are the middle of the two when both are given.
struct PhKeypointLayout {
  int nose = -1, leftEar = -1, rightEar = -1;
  int leftShoulder = -1, rightShoulder = -1, leftElbow = -1, rightElbow = -1;
  int leftWrist = -1, rightWrist = -1, leftHip = -1, rightHip = -1;
  int leftKnee = -1, rightKnee = -1, leftAnkle = -1, rightAnkle = -1;
  int leftToe = -1, rightToe = -1, leftToe2 = -1, rightToe2 = -1;
  int leftEye = -1, rightEye = -1;
  // The knuckles of the index and little fingers.
  int leftIndex = -1, rightIndex = -1, leftPinky = -1, rightPinky = -1;
  // Left / right pairs.
  std::vector<std::pair<int, int>> mirror;
};
// COCO's 17 (RTMPose body7), Halpe's 26 (adds the toes), BlazePose's 33.
PH_API const PhKeypointLayout &phCocoLayout();
PH_API const PhKeypointLayout &phHalpeLayout();
PH_API const PhKeypointLayout &phBlazePoseLayout();

// ── BlazePose (MediaPipe's pose landmarks) ────────────────────────────────
// The landmark model as opencv_zoo exports it (pose_estimation_mediapipe,
// Apache-2.0): a square of the picture around the body, turned so the body
// stands up in it, RGB 0..1, [1, 256, 256, 3]; out 39 landmarks in the square
// (x y z visibility presence), a presence, and the same 39 in metres -- the
// body's own 3D shape about the middle of its hips, which no picture-plane
// model gives. 33 are the body's; 33 and 34 of the extra six are where the
// next square goes (the hips' middle, and a point as far out as the body is).

// The square: its centre and side in the picture's pixels, and how far it is
// turned (radians, the picture's y down).
struct PhPoseRoi {
  float centerX = 0.0f, centerY = 0.0f, size = 0.0f, rotation = 0.0f;
};
// Around a person's box, upright, widened by `enlarge`.
PH_API PhPoseRoi phLandmarkRoiOfBox(const PhPersonBox &box,
                                    float enlarge = 1.25f);
PH_API std::shared_ptr<PhTensor>
phLandmarkInput(const PhImage &rgb, const PhPoseRoi &roi, int size);

struct PhLandmarks {
  float presence = 0.0f; // how sure the model is a body is there, 0..1
  // In the picture's pixels; score = visibility, 0..1.
  std::vector<PhKeypoint2d> image;
  // Metres from the middle of the hips, in a Skeleton's axes (x right, y up,
  // z away from the camera), turned back as the square was.
  std::vector<PhVector3f> world;
};
PH_API PhLandmarks phReadLandmarks(const PhTensorMap &outputs,
                                   const PhPoseRoi &roi, int size);
// Where to look next frame: the square the landmarks' alignment points make
// (turned with the body). Nullopt when the model did not give them.
PH_API std::optional<PhPoseRoi>
phLandmarkRoiOfLandmarks(const PhLandmarks &landmarks, float enlarge = 1.25f);

// Keypoints in 3D, in the frame a Skeleton is in, for the lift below.
struct PhKeypoint3d {
  PhVector3f position = PhVector3f::Zero();
  float confidence = 0.0f; // 0 when not seen
};

// Where the camera stands, to put what it sees on the floor: `height` metres
// above it, pitched `tilt` radians down.
struct PhCameraPlacement {
  float height = 1.0f;
  float tilt = 0.0f;
};

// Keypoints found in a depth frame's registered colour (the same pixel grid
// as its depth) lifted to 3D: each at the depth around it -- the nearer of
// what is there, so a wrist at the body's edge is the wrist and not the wall
// behind -- in a Skeleton's frame (x right, y up, z away from the camera, the
// floor at y = 0). A keypoint under `threshold`, or with no depth around it,
// is not seen.
PH_API std::vector<PhKeypoint3d>
phLiftKeypoints(std::span<const PhKeypoint2d> keypoints,
                const PhDepthFrame &depth, const PhCameraPlacement &camera,
                float threshold = 0.3f);

// BlazePose's body placed in the room from one picture, without depth: its
// metric shape as the model gives it, put as far from the camera as its size
// in the picture says (each limb's length across the picture against its
// length in metres), on the floor. `intrinsics` invalid: a 50 degree vertical
// field of view is taken. The distance is the weak part -- a crouch or a limb
// pointing at the camera both shorten what the picture shows.
PH_API std::vector<PhKeypoint3d>
phPlaceLandmarks(const PhLandmarks &landmarks, PhCameraIntrinsics intrinsics,
                 int pictureWidth, int pictureHeight,
                 const PhCameraPlacement &camera, float threshold = 0.5f);

// The body the keypoints make, as humanoid bones by VRM's names: hips, spine,
// neck, head, arms from the upper arm, legs to the foot, and what the rest has
// of the parts below. Hips, spine and neck are made from the hips and
// shoulders. At rest it stands in a T-pose facing -z with its left at +x, its
// bones as long as `lengths` (phMeasureBody) says. No rotations: a retarget
// turns each bone to point where it points -- the head where the eyes look,
// a hand as its knuckles lie (phHumanoidSwingFromPositions).
PH_API PhSkeletonFrame
phBodyFromKeypoints(std::span<const PhKeypoint3d> keypoints,
                    std::shared_ptr<const std::vector<PhSkeletonJoint>> rest,
                    const PhKeypointLayout &layout = phHalpeLayout());

// How long the body's bones are, from keypoints, blended into `lengths` (one
// per bone of the rest) by `blend` (1 takes these alone). Bones not seen keep
// their length.
struct PhBodyLengths {
  float hipWidth = 0.22f, shoulderWidth = 0.36f;
  float torso = 0.5f, neck = 0.12f; // hips to neck, neck to head
  float upperArm = 0.28f, lowerArm = 0.26f;
  float upperLeg = 0.42f, lowerLeg = 0.42f, ankle = 0.08f, foot = 0.14f;
  // From ear to ear, and the middle of the eyes from the head between them:
  // up, and forward. As a model places the face, which need not be as a face
  // is (BlazePose's is flattened).
  float earWidth = 0.14f, eyesUp = 0.01f, eyesForward = 0.085f;
};
PH_API void phMeasureBody(std::span<const PhKeypoint3d> keypoints,
                          PhBodyLengths &lengths, float blend,
                          const PhKeypointLayout &layout = phHalpeLayout());
// The parts of a body a model's keypoints may or may not give: the toes, the
// eyes (with the ears: the head between them is where they are put from) and
// the knuckles of the index and little fingers (which turn the hands).
struct PhBodyParts {
  bool toes = false;
  bool eyes = false;
  bool knuckles = false;
  bool operator==(const PhBodyParts &) const = default;
};
PH_API PhBodyParts phBodyPartsOf(const PhKeypointLayout &layout,
                                 size_t keypointCount);
// The T-pose skeleton of a body so long, with those parts.
PH_API std::shared_ptr<const std::vector<PhSkeletonJoint>>
phBodyRest(const PhBodyLengths &lengths, const PhBodyParts &parts = {});
