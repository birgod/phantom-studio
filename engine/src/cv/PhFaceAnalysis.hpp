#pragma once

#include "device/sensor/PhFaces.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <map>
#include <optional>
#include <string>

class PhImage;

// What a face's points say, worked out here rather than by any library: the
// same from dlib's points as from OpenCV's.

// YuNet's five (PhFaceLandmarks::Points5) from what a face carries: as they
// are, or from the 68 (the eyes' centres, the tip of the nose, the corners of
// the mouth). dlib's five have no mouth, so nothing from them.
PH_API std::optional<std::array<PhVector2f, 5>>
phFacePoints5(const PhFace &face);

// The two eyes' centres (the face's right, then its left), from any layout.
PH_API std::optional<std::array<PhVector2f, 2>> phFaceEyes(const PhFace &face);

// How a face is set, from its 68 points, each scaled by the distance between
// the eyes so that it does not change with how near the face is. Measured
// across the face, so a head tilted to one side reads the same. The defaults
// are a face at rest as dlib's 68 points have it (the middle of two dozen
// faces with their mouths shut).
struct PhFaceMeasures {
  float eyeOpenRight = 0.30f; // the eye's height over its width
  float eyeOpenLeft = 0.30f;
  float mouthOpen = 0.01f;  // between the inner lips
  float mouthWidth = 0.85f; // corner to corner
  float smileRight = 0.0f;  // how far the corner is above the lips' middle
  float smileLeft = 0.0f;
  float browInnerRight = 0.24f; // the brow's inner end above the eye's corner
  float browInnerLeft = 0.24f;
  float browOuterRight = 0.13f; // the brow's outer end above the eye's corner
  float browOuterLeft = 0.13f;

  bool operator==(const PhFaceMeasures &) const = default;
};

PH_API std::optional<PhFaceMeasures> phFaceMeasures(const PhFace &face);

// ARKit's blend shapes, 0 to 1, as far as the measures say them against a
// face at rest (`neutral`: a typical one, or this person's own): eyeBlink*,
// eyeWide*, jawOpen, mouthSmile*, mouthPucker, browInnerUp, browOuterUp*,
// browDown*. Left and right are the face's own.
PH_API std::map<std::string, float>
phFaceExpressions(const PhFaceMeasures &measures,
                  const PhFaceMeasures &neutral = {});

// The same expressions with left and right swapped: for a figure that is to
// move as a mirror does.
PH_API std::map<std::string, float>
phMirrorFaceExpressions(const std::map<std::string, float> &expressions);

// Where the head is and how it is turned (PhFace::headPosition / headRotation)
// from its points through the camera's lens: the pose that puts an average
// face's points where they were seen. Needs Points5 or Ibug68 (phFacePoints5).
// The distance is as right as the average face's size is for this one.
struct PhHeadPose {
  PhVector3f position = PhVector3f::Zero(); // optical frame, metres
  PhQuaternionf rotation = PhQuaternionf::Identity();
  float error = 0.0f; // pixels, root mean square
};
PH_API std::optional<PhHeadPose>
phSolveHeadPose(const PhFace &face, const PhCameraIntrinsics &intrinsics);

// The average face phSolveHeadPose fits: its five points (Points5's order) in
// metres, in the frame of a head facing the camera squarely (x towards the
// picture's right, y down, z away; the tip of the nose at the origin).
PH_API std::array<PhVector3f, 5> phAverageFace5();

// A lens for a picture that has none: a webcam's, 60 degrees across.
PH_API PhCameraIntrinsics phAssumedFaceLens(int width, int height);

// The head pose in a scene's axes, as a Pose sensor reports it (x right, y up,
// z forward from the camera): the face looks down the node's +z, so a head
// facing the camera squarely is turned half round.
PH_API PhVector3f phHeadPositionInScene(const PhVector3f &optical);
PH_API PhQuaternionf phHeadRotationInScene(const PhQuaternionf &optical);

// Boxes and points drawn on a copy of the picture, RGBA8: a face known to be
// someone in green, one not in yellow, its points in cyan.
PH_API std::shared_ptr<PhImage> phDrawFaces(const PhImage &picture,
                                            const std::vector<PhFace> &faces);
