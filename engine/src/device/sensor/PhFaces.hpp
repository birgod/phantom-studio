#pragma once

#include "core/PhPointCloud.hpp"
#include "device/sensor/PhSensors.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Faces seen in a picture: where each is, the points on it, who it is and how
// it is turned. What a face tracker publishes, and what a face detector, a
// landmarker and a recogniser fill in turn (PhFaceProvider.hpp).

// Which points a face carries, in which order. Left and right are the face's
// own: its right eye is the one on the left of a picture of it.
enum class PhFaceLandmarks : uint8_t {
  None,
  // dlib's five: the corners of the right eye (outer, inner), of the left eye
  // (outer, inner), and the bottom of the nose.
  EyeCorners5,
  // YuNet's five (and SFace's): the centres of the right and left eyes, the tip
  // of the nose, the right and left corners of the mouth.
  Points5,
  // iBUG 300-W's 68: the jaw (0-16), the brows (17-26), the nose (27-35), the
  // eyes (36-47) and the mouth (48-67).
  Ibug68,
};

struct PhFace {
  // The box around it, in the picture's pixels from its top left.
  float x = 0.0f;
  float y = 0.0f;
  float width = 0.0f;
  float height = 0.0f;
  // How sure the detector is. Its own scale: compare it only with the same
  // detector's.
  float score = 0.0f;

  PhFaceLandmarks layout = PhFaceLandmarks::None;
  std::vector<PhVector2f> landmarks; // pixels

  // What the face looks like as a recogniser sees it, and which recogniser
  // (descriptors from two are not comparable). Empty when none looked.
  std::vector<float> descriptor;
  std::string descriptorSpace;

  // Followed from picture to picture: the same id for as long as it is the
  // same face. 0 from a single picture.
  int id = 0;
  // Who it is, among the people a tracker knows; empty when nobody. `distance`
  // is how far its descriptor was from theirs, in the recogniser's measure.
  std::string person;
  float distance = 0.0f;

  // Where the head is and how it is turned, in the camera's optical frame (x
  // right, y down, z forward, metres): at no rotation it faces the camera
  // squarely. Only from points enough to say (Points5 or Ibug68) and an
  // assumed face size, so the distance is as good as that guess.
  bool hasHead = false;
  PhVector3f headPosition = PhVector3f::Zero();
  PhQuaternionf headRotation = PhQuaternionf::Identity();

  // ARKit's blend shapes ("eyeBlinkLeft", "jawOpen") as far as the points can
  // say them: from Ibug68 only.
  std::map<std::string, float> expressions;
};

struct PhFaceFrame {
  static constexpr const char *kKind = "Faces";
  PhSensorStamp stamp;
  // The picture they were found in.
  int width = 0;
  int height = 0;
  PhCameraIntrinsics intrinsics;
  std::vector<PhFace> faces;
};

// The heads that have a place, as points in the camera's optical frame.
PH_API std::shared_ptr<PhPointCloud>
phSensorPoints(const PhFaceFrame &frame, const PhSensorViewParams &params);

using PhFaceSensor = PhSensorOf<PhFaceFrame>;
