#pragma once

#include "calibration/PhCalibrationProvider.hpp"
#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// The ways of solving camera calibration there are, and the way to ask. Nobody
// holds a provider: it is a plugin's code, so a question is put through here,
// and unregistering waits for the questions under way. Safe from any thread.
class PH_API PhCalibrationServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCalibrationServer();
  ~PhCalibrationServer() override;

  PhCalibrationServer(const PhCalibrationServer &) = delete;
  PhCalibrationServer &operator=(const PhCalibrationServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Replaces a provider of the same name.
  void registerProvider(std::shared_ptr<PhCalibrationProvider> provider);
  void unregisterProvider(const std::string &name);
  std::vector<std::string> getProviderNames() const;
  bool hasProvider() const;

  // What PhCalibrationProvider answers, from the first provider registered.
  // With none: nothing drawn, nothing found, and unsolved with the reason.
  std::shared_ptr<PhImage> drawBoard(const PhCalibrationBoard &board,
                                     int pixelsPerCell) const;
  PhBoardDetection detectBoard(const PhImage &image,
                               const PhCalibrationBoard &board) const;
  PhIntrinsicsSolution
  solveIntrinsics(const std::vector<PhCalibrationView> &views, int width,
                  int height, const PhIntrinsicsOptions &options) const;
  PhPoseSolution solvePose(const PhCameraIntrinsics &intrinsics,
                           const PhCalibrationView &view) const;
  std::vector<PhPictureMatches> matchPictures(
      const std::vector<std::shared_ptr<const PhImage>> &pictures) const;
  // The same with some of the points wrong: the pose most of them agree on to
  // within `tolerance` pixels, from those that do. What rays cast into a model
  // need, which is never all of it right about the room.
  PhPoseSolution solvePoseAllowingStrays(const PhCameraIntrinsics &intrinsics,
                                         const PhCalibrationView &view,
                                         float tolerance = 3.0f,
                                         int attempts = 300) const;
};
