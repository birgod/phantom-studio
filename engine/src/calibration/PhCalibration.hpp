#pragma once

#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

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

// What is printed on a board.
//   ChArUco            squares with a marker in each white one: every corner
//                      has an id, so part of the board is enough
//   Chessboard         plain squares with a white border of one square, the
//                      first corner square black: the whole board has to be in
//                      view
//   Circles            dark circles in a grid, found as blobs: the whole board
//   AsymmetricCircles  every other row shifted by a step: the rows a step
//                      apart, the circles in a row two steps apart
enum class PhBoardPattern : uint8_t {
  ChArUco,
  Chessboard,
  Circles,
  AsymmetricCircles,
};

// A calibration board. `columns` and `rows` count squares on a board of squares
// and circles on a board of circles, as you would count them on the print: a
// chessboard OpenCV calls 10 x 7, by its inner corners, is 11 x 8 here.
//
// Its frame is the optical convention's (x right, y down, z into the board, as
// looked at), with the origin at the middle of the board. In a scene, a node
// holding the board has the board's x, -y, z: seen by someone looking along the
// node's +z, x runs right and y up (phBoardPointInNode).
struct PH_API PhCalibrationBoard {
  PhBoardPattern pattern = PhBoardPattern::ChArUco;
  int columns = 8;
  int rows = 6;
  // Metres between neighbouring corners, or between neighbouring rows of
  // circles. One cell of the picture is this big.
  float spacing = 0.04f;
  float markerLength = 0.03f;   // metres, ChArUco
  float circleDiameter = 0.02f; // metres, circles
  // Light circles on dark, for a board a projector throws: it lights only what
  // it has to, and the rest of the room stays dark.
  bool lightOnDark = false;
  PhArucoDictionary dictionary = PhArucoDictionary::Dict5x5_100;

  // The points that are found: corners or the middles of circles, numbered
  // along the rows from the top left.
  int pointColumns() const;
  int pointRows() const;
  int pointCount() const { return pointColumns() * pointRows(); }
  // Where a point is on the picture, in cells from its top left. The one place
  // that says how a pattern is laid out.
  PhVector2f pointCell(int id) const;
  PhVector3f pointPosition(int id) const;

  // The picture, in cells: the pattern with whatever it needs around it.
  int cellsAcross() const;
  int cellsDown() const;
  float width() const { return static_cast<float>(cellsAcross()) * spacing; }
  float height() const { return static_cast<float>(cellsDown()) * spacing; }

  // Whether it can be found when only part of it is in view.
  bool isFoundInPart() const { return pattern == PhBoardPattern::ChArUco; }
  // Whether turning it upside down gives a different picture. If not, nothing
  // can say which way up a view of it is: a lens does not care, but a position
  // solved from it holds only while it is kept the way up it was meant to be.
  bool hasWayUp() const;
  // Whether it can exist: enough cells, something that fits in a cell, a
  // dictionary with a marker for each white square, and for a board without
  // ids, a shape that does not look the same turned a quarter.
  bool isValid() const;

  bool operator==(const PhCalibrationBoard &) const = default;
};

// A board point in the frame of a scene node holding the board.
PH_API PhVector3f phBoardPointInNode(const PhCalibrationBoard &board, int id);

// Whether a picture holding both could read one as the other.
PH_API bool phBoardsConfusable(const PhCalibrationBoard &a,
                               const PhCalibrationBoard &b);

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

// Several cameras' pictures of one place of the board, taken together: one
// view each, in the cameras' order, with no ids for a camera that did not see
// it.
struct PH_API PhCameraGroupView {
  std::vector<PhBoardView> cameras;

  bool operator==(const PhCameraGroupView &) const = default;
};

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
  // A straight lens, no coefficients at all: for few views, or a lens known to
  // bend nothing.
  bool noDistortion = false;
};

struct PhIntrinsicsSolution {
  bool solved = false;
  std::string error;
  PhCameraIntrinsics intrinsics;
  double rms = 0.0;            // pixels, over every point
  std::vector<double> viewRms; // pixels, per view
};

// Places two pictures of a set both show, as pixels: found by how they look, so
// some are wrong.
struct PhPictureMatches {
  int a = 0;
  int b = 0;
  std::vector<PhVector2f> inA;
  std::vector<PhVector2f> inB;
};

struct PhPoseSolution {
  bool solved = false;
  std::string error;
  // Object frame -> optical frame.
  PhMatrix4f opticalFromObject = PhMatrix4f::Identity();
  double rms = 0.0;   // pixels
  size_t inliers = 0; // of the points, when it was solved allowing for strays
};

// Where a camera node has to be for a pose it solved to hold: its world matrix,
// given the world matrix of the node holding the object. The optical and scene
// frames are mirrored, so this is not simply the inverse of the pose.
PH_API PhMatrix4f phCameraWorldFromPose(const PhMatrix4f &opticalFromObject,
                                        const PhMatrix4f &objectWorld);
