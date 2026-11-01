#pragma once

#include "PhApi.hpp"
#include "PhMlTypes.hpp"
#include "PhSensor.hpp"
#include <memory>
#include <optional>
#include <span>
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

struct PhPersonBox {
  float x1 = 0.0f, y1 = 0.0f, x2 = 0.0f, y2 = 0.0f;
  float score = 0.0f;
};

struct PhKeypoint2d {
  float x = 0.0f, y = 0.0f; // pixels of the picture
  float score = 0.0f;       // the model's confidence (not 0..1 strictly)
};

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

// The body the keypoints make, as humanoid bones by VRM's names: hips, spine,
// neck, head, arms from the upper arm, legs to the foot (and the toes when the
// layout has them). Hips, spine and neck are made from the hips and shoulders.
// At rest it stands in a T-pose facing -z with its left at +x, its bones as
// long as `lengths` (phMeasureBody) says. No rotations: a retarget turns each
// bone to point where it points.
PH_API PhSkeletonFrame
phBodyFromKeypoints(std::span<const PhKeypoint3d> keypoints,
                    std::shared_ptr<const std::vector<PhSkeletonJoint>> rest);

// How long the body's bones are, from keypoints, blended into `lengths` (one
// per bone of the rest) by `blend` (1 takes these alone). Bones not seen keep
// their length.
struct PhBodyLengths {
  float hipWidth = 0.22f, shoulderWidth = 0.36f;
  float torso = 0.5f, neck = 0.12f; // hips to neck, neck to head
  float upperArm = 0.28f, lowerArm = 0.26f;
  float upperLeg = 0.42f, lowerLeg = 0.42f, ankle = 0.08f, foot = 0.14f;
};
PH_API void phMeasureBody(std::span<const PhKeypoint3d> keypoints,
                          PhBodyLengths &lengths, float blend);
// The T-pose skeleton of a body so long.
PH_API std::shared_ptr<const std::vector<PhSkeletonJoint>>
phBodyRest(const PhBodyLengths &lengths, bool toes);
