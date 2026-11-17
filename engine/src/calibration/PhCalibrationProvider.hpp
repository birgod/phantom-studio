#pragma once

#include "calibration/PhCalibration.hpp"
#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PhImage;

// A way of solving camera calibration, registered by name with
// PhProviderServer. The engine only asks: finding boards and fitting lenses
// is what vision libraries are for, and a plugin brings one (PhantomOpenCV).
//
// Called from any thread, several at once.
class PhCalibrationProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "calibration";
  virtual ~PhCalibrationProvider() = default;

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

// What PhCalibrationProvider answers, from the default provider registered
// (PhProviderServer). With none: nothing drawn, nothing found, and unsolved
// with the reason. Safe from any thread.
PH_API bool phCalibrationAvailable();
PH_API std::shared_ptr<PhImage> phDrawBoard(const PhCalibrationBoard &board,
                                            int pixelsPerCell);
PH_API PhBoardDetection phDetectBoard(const PhImage &image,
                                      const PhCalibrationBoard &board);
PH_API PhIntrinsicsSolution
phSolveIntrinsics(const std::vector<PhCalibrationView> &views, int width,
                  int height, const PhIntrinsicsOptions &options);
PH_API PhPoseSolution phSolvePose(const PhCameraIntrinsics &intrinsics,
                                  const PhCalibrationView &view);
PH_API std::vector<PhPictureMatches>
phMatchPictures(const std::vector<std::shared_ptr<const PhImage>> &pictures);
// The same with some of the points wrong: the pose most of them agree on to
// within `tolerance` pixels, from those that do. What rays cast into a model
// need, which is never all of it right about the room.
PH_API PhPoseSolution phSolvePoseAllowingStrays(
    const PhCameraIntrinsics &intrinsics, const PhCalibrationView &view,
    float tolerance = 3.0f, int attempts = 300);
