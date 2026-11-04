#pragma once

#include "PhApi.hpp"
#include "PhCameraIntrinsics.hpp"
#include "PhMatrix.hpp"
#include "PhVector.hpp"
#include <cstdint>
#include <string>
#include <vector>

// What calibrating a camera works with, none of it knowing how it is solved or
// which asset asked: the board and what was seen of it, and the answers. The
// solving is a provider's (PhCalibrationProvider.hpp).

// The marker sets a ChArUco board can be printed with, in OpenCV's order.
enum class PhArucoDictionary : uint8_t {
  Dict4x4_50,
  Dict4x4_100,
  Dict4x4_250,
  Dict4x4_1000,
  Dict5x5_50,
  Dict5x5_100,
  Dict5x5_250,
  Dict5x5_1000,
  Dict6x6_50,
  Dict6x6_100,
  Dict6x6_250,
  Dict6x6_1000,
  Dict7x7_50,
  Dict7x7_100,
  Dict7x7_250,
  Dict7x7_1000,
};

// A ChArUco board: a chessboard with a marker in each white square, so a corner
// is known by its id even when only part of the board is in view.
//
// Its frame is the optical convention's (x right, y down, z into the board, as
// looked at), with the origin at the middle of the board. In a scene, a node
// holding the board has the board's x, -y, z: seen by someone looking along the
// node's +z, x runs right and y up (phBoardCornerInNode).
struct PH_API PhCalibrationBoard {
  int squaresX = 8;
  int squaresY = 6;
  float squareLength = 0.04f; // metres
  float markerLength = 0.03f; // metres
  PhArucoDictionary dictionary = PhArucoDictionary::Dict5x5_100;

  // The inner corners, numbered along the rows from the top left.
  int cornerCount() const { return (squaresX - 1) * (squaresY - 1); }
  float width() const { return static_cast<float>(squaresX) * squareLength; }
  float height() const { return static_cast<float>(squaresY) * squareLength; }
  PhVector3f cornerPosition(int id) const;
  // Whether it can exist: enough squares, a marker smaller than its square, and
  // a dictionary with a marker for each white square.
  bool isValid() const;

  bool operator==(const PhCalibrationBoard &) const = default;
};

// A board corner in the frame of a scene node holding the board.
PH_API PhVector3f phBoardCornerInNode(const PhCalibrationBoard &board, int id);

// What of a board was found in one picture: pixels with their centres at whole
// coordinates, as PhCameraIntrinsics has them.
struct PhBoardDetection {
  int width = 0;
  int height = 0;
  std::vector<int> ids;
  std::vector<PhVector2f> pixels;
};

// One picture's detection as it is kept and saved.
struct PH_API PhBoardView {
  int width = 0;
  int height = 0;
  std::vector<int> ids;
  std::vector<float> pixels; // x, y per id

  bool operator==(const PhBoardView &) const = default;
};

PH_API PhBoardView phBoardViewOf(const PhBoardDetection &detection);

// How far apart two views of the board are, in pixels: the mean distance of the
// corners both saw. Negative when they share too few to say.
PH_API float phBoardViewDistance(const PhBoardView &a, const PhBoardView &b);

// How differently the two see the board's shape, in pixels: the same distance
// with where it is and how big it is taken out. Tilting a board on the spot
// barely moves its corners, and is what shows a lens its focal length.
PH_API float phBoardViewShapeDistance(const PhBoardView &a,
                                      const PhBoardView &b);

// Known points and where they were seen.
struct PhCalibrationView {
  std::vector<PhVector3f> objectPoints; // optical convention (see above)
  std::vector<PhVector2f> imagePoints;
};

// How much of a lens to solve for. More coefficients fit more lenses and need
// better coverage of the frame: with too few views a high order fits the noise
// and bends the corners, however low its error.
enum class PhLensModel : uint8_t {
  Radial2,  // k1 k2 p1 p2: most lenses
  Radial3,  // and k3: wide angle
  Rational, // k1..k6 p1 p2: strong distortion
  Fisheye,  // Kannala-Brandt k1..k4
};

struct PhIntrinsicsOptions {
  PhLensModel model = PhLensModel::Radial2;
  bool fixPrincipalPoint = false;
  bool fixAspectRatio = false;
  bool zeroTangent = false;
  // A straight lens, no coefficients at all: what a renderer that throws light
  // through a matrix can take from a projector.
  bool noDistortion = false;
};

struct PhIntrinsicsSolution {
  bool solved = false;
  std::string error;
  PhCameraIntrinsics intrinsics;
  double rms = 0.0;            // pixels, over every point
  std::vector<double> viewRms; // pixels, per view
};

struct PhPoseSolution {
  bool solved = false;
  std::string error;
  // Object frame -> optical frame.
  PhMatrix4f opticalFromObject = PhMatrix4f::Identity();
  double rms = 0.0; // pixels
};

// Where a camera node has to be for a pose it solved to hold: its world matrix,
// given the world matrix of the node holding the object. The optical and scene
// frames are mirrored, so this is not simply the inverse of the pose.
PH_API PhMatrix4f phCameraWorldFromPose(const PhMatrix4f &opticalFromObject,
                                        const PhMatrix4f &objectWorld);
