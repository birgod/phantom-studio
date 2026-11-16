#pragma once

#include "calibration/PhCalibration.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <string>
#include <vector>

// The geometry of relating one thing to another: closed forms and small
// refinements, with nothing here to find or to see, so they need no vision
// library and no hardware to be checked.

// `to = pose * from`, the rotation and translation that best lay one set of
// points on another (Kabsch): a tracker's space on a scene, two scanners.
struct PhRigidSolution {
  bool solved = false;
  std::string error;
  PhMatrix4f toFromFrom = PhMatrix4f::Identity();
  double rms = 0.0; // metres
};
PH_API PhRigidSolution phSolveRigid(const std::vector<PhVector3f> &from,
                                    const std::vector<PhVector3f> &to);

// A camera or a projector known only by where known points land, all of it at
// once: its lens as well as its pose, as a matrix fitted directly and then
// refined. Takes a lens shift of any size, which is what a projector has. The
// points have to surround a volume: on one plane they say nothing of the focal
// length without other views.
struct PhProjectionSolution {
  bool solved = false;
  std::string error;
  PhCameraIntrinsics intrinsics;
  PhMatrix4f opticalFromObject = PhMatrix4f::Identity();
  double rms = 0.0; // pixels
};
PH_API PhProjectionSolution phSolveProjection(
    const std::vector<PhVector3f> &objectPoints,
    const std::vector<PhVector2f> &imagePoints, int width, int height);

// The same with some of the points wrong: the lens and pose most of them agree
// on to within `tolerance` pixels, from those that do.
PH_API PhProjectionSolution phSolveProjectionAllowingStrays(
    const std::vector<PhVector3f> &objectPoints,
    const std::vector<PhVector2f> &imagePoints, int width, int height,
    float tolerance = 3.0f, int attempts = 200);

// Something rigidly carried by what is tracked -- a camera on a robot's hand or
// on a tracked head -- seen from several places. Each view is where the carrier
// was in its base's frame and where the object in view was in the camera's, and
// the object stayed put. Rotations have to differ about at least two axes: a
// carrier that only pans says nothing along its pan axis.
struct PhHandEyeSolution {
  bool solved = false;
  std::string error;
  PhMatrix4f toolFromOptical = PhMatrix4f::Identity();
  // Where the object stood, in the base's frame.
  PhMatrix4f baseFromObject = PhMatrix4f::Identity();
  double positionRms = 0.0; // metres: how far the views disagree on the object
  double rotationRms = 0.0; // radians
};
PH_API PhHandEyeSolution
phSolveHandEye(const std::vector<PhMatrix4f> &baseFromTool,
               const std::vector<PhMatrix4f> &opticalFromObject);

// The same answer, moved until the corners of every view land where they were
// seen. A board far away says little of its own tilt in any one view, and
// solving from those poses alone carries that into the answer as centimetres;
// all the views' pixels together pin it down. `rms` is what is left, in pixels.
struct PhHandEyeRefinement {
  PhHandEyeSolution solution;
  double rms = 0.0;
};
PH_API PhHandEyeRefinement phRefineHandEye(
    const PhHandEyeSolution &start, const std::vector<PhMatrix4f> &baseFromTool,
    const std::vector<PhCalibrationView> &views,
    const std::vector<PhCameraIntrinsics> &lenses);

// Several cameras, each with its lens known, that saw a board together from
// several places: where each camera is from the first (what OpenCV's
// stereoCalibrate does for two, for any number). `views[v][c]` is what camera
// c saw of the board at place v -- no points where it did not see it -- and
// `poses[v][c]` the board's pose in its optical frame found from that alone.
// A camera need only share views with some other camera, not with the first:
// they are joined through whoever saw what. All of it is then fitted together,
// every corner's pixel in every camera at once.
struct PhCameraGroupSolution {
  bool solved = false;
  std::string error;
  // Optical frame of the first camera -> each's (the first's is the identity).
  std::vector<PhMatrix4f> fromFirst;
  // Where the board was at each place, in the first's optical frame.
  std::vector<PhMatrix4f> boards;
  double rms = 0.0;              // pixels, over every corner
  std::vector<double> cameraRms; // pixels, per camera
  std::vector<double> viewRms;   // pixels, per place
};
PH_API PhCameraGroupSolution
phSolveCameraGroup(const std::vector<PhCameraIntrinsics> &lenses,
                   const std::vector<std::vector<PhCalibrationView>> &views,
                   const std::vector<std::vector<PhMatrix4f>> &poses);

// A zoom lens at one more of its stops, the camera having stayed put: where the
// board is was found at a stop whose lens is known, and only what a zoom
// changes is left to find -- the focal length, the centre, how far along its
// axis the point the camera sees from has slid, and the bending. No stop leans
// on the one before, so nothing builds up over a sweep, and it does not matter
// how little of the board a stop sees.
//
// What the view cannot tell is taken from `previous`, and said: the slide of
// the entrance pupil when the board's depth does not show in the view (at the
// long end a board looks flat, and a nearer board and a longer lens look
// alike), the bending when the corners stay near the middle of the picture.
struct PhZoomStopSolution {
  bool solved = false;
  std::string error;
  PhCameraIntrinsics intrinsics;
  float nodalShift = 0.0f; // metres forward of where the known stop sees from
  double rms = 0.0;        // pixels
  bool nodalHeld = false;
  bool bendHeld = false;
};
PH_API PhZoomStopSolution phSolveZoomStop(const PhCalibrationView &view,
                                          const PhMatrix4f &opticalFromObject,
                                          const PhCameraIntrinsics &previous,
                                          float previousShift);

// A plane: the points with dot(normal, x) = distance.
struct PhPlane {
  PhVector3f normal = PhVector3f(0.0f, 0.0f, 1.0f);
  float distance = 0.0f;
};

// The plane most of these points lie on, within `tolerance` metres, and how
// many do. Fitted through all of them at the end, not just the few that found
// it.
struct PhPlaneFit {
  bool found = false;
  PhPlane plane;
  size_t inliers = 0;
  double rms = 0.0; // metres
};
PH_API PhPlaneFit phFitPlane(const std::vector<PhVector3f> &points,
                             float tolerance);

// `a = pose * b`, from one plane seen in each frame at several attitudes. Two
// sensors that share no feature they can both name still both see a board's
// face. Takes at least three planes whose normals span all three directions.
PH_API PhRigidSolution phSolveFromPlanes(const std::vector<PhPlane> &a,
                                         const std::vector<PhPlane> &b);

// The plane a board's face lies on (z = 0 in its own frame), in the frame
// `pose` takes the board into: how a camera that sees a board sees a plane.
PH_API PhPlane phBoardPlane(const PhMatrix4f &opticalFromBoard);

// Where a ray from the camera through this pixel meets the plane z = 0 of the
// frame `opticalFromPlane` is the pose of. What makes a camera that knows where
// a surface is able to say where on it a projector's pattern landed. False when
// it runs parallel or points away.
PH_API bool phPixelOnPlane(const PhCameraIntrinsics &intrinsics,
                           const PhMatrix4f &opticalFromPlane, float u, float v,
                           PhVector3f &onPlane);

// The average of rigid poses: what several views say of one relation.
PH_API PhMatrix4f phAveragePose(const std::vector<PhMatrix4f> &poses);
