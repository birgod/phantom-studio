#pragma once

#include "calibration/PhCalibration.hpp"

#include <memory>
#include <string>
#include <vector>

class PhImage;

// A way of solving camera calibration, registered by name with
// PhCalibrationServer. The engine only asks: finding boards and fitting lenses
// is what vision libraries are for, and a plugin brings one (PhantomOpenCV).
//
// Called from any thread, several at once.
class PhCalibrationProvider {
public:
  virtual ~PhCalibrationProvider() = default;

  virtual std::string name() const = 0;

  // The board as a picture, `pixelsPerCell` to a square and nothing around
  // it, RGBA8. Null when it cannot be drawn.
  virtual std::shared_ptr<PhImage> drawBoard(const PhCalibrationBoard &board,
                                             int pixelsPerCell) = 0;

  // The corners of the board found in a picture. Empty ids when it is not
  // there.
  virtual PhBoardDetection detectBoard(const PhImage &image,
                                       const PhCalibrationBoard &board) = 0;

  // A lens from several views of known points.
  virtual PhIntrinsicsSolution
  solveIntrinsics(const std::vector<PhCalibrationView> &views, int width,
                  int height, const PhIntrinsicsOptions &options) = 0;

  // Where the camera was for one view, through known optics.
  virtual PhPoseSolution solvePose(const PhCameraIntrinsics &intrinsics,
                                   const PhCalibrationView &view) = 0;

  // What each pair of pictures has in common. Null pictures are left out, as
  // are pairs with nothing. Nothing from a provider that cannot look.
  virtual std::vector<PhPictureMatches>
  matchPictures(const std::vector<std::shared_ptr<const PhImage>> &pictures) {
    (void)pictures;
    return {};
  }
};
