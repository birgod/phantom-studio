#pragma once

#include "PhBoardCalibratorResource.hpp"

// One view: a printed board and a projected one, seen together on one flat
// wall.
struct PH_API PhProjectorView {
  PhBoardView printed;
  PhBoardView projected;
  bool operator==(const PhProjectorView &) const = default;
};

// Calibrating a projector with a camera whose lens is known. A projector cannot
// see, so a camera sees for it: a printed board says where a flat surface is,
// and each corner of a board the projector throws onto that surface is then a
// place on it. A place, and the projector pixel it came from, is what a
// camera's calibration has too. Move the surface about and it solves the same
// way.
//
// The projector shows the Projected Board (sized to its screen, and of another
// marker dictionary than the printed one, or one is taken for the other). Keep
// the two side by side on the surface; each view needs both in sight.
//
// The answer is a lens with a lens shift and a place relative to the camera,
// which a projector takes from here (PhApplyProjectorCalibrationCommand).
class PH_API PhProjectorCalibratorResource : public PhBoardCalibratorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhProjectorCalibratorResource();
  ~PhProjectorCalibratorResource() override;

  PhSharedRef<PhCalibrationBoardResource> getPrintedBoard() const;
  void setPrintedBoard(PhSharedRef<PhCalibrationBoardResource> board);
  PhSharedRef<PhCalibrationBoardResource> getProjectedBoard() const;
  void setProjectedBoard(PhSharedRef<PhCalibrationBoardResource> board);
  // The fewest corners of each board a view has to show.
  int getMinCorners() const;
  void setMinCorners(int corners);

  std::vector<PhProjectorView> getViews() const;
  void setViews(const std::vector<PhProjectorView> &views);
  int getViewCount() const;

  bool capture();
  void clearViews();
  bool solve();
  bool hasSolution() const;
  PhCameraIntrinsics getIntrinsics() const;
  // Where the projector is: optical frame of the camera -> its own.
  PhMatrix4f getOpticalFromCamera() const;
  double getRms() const;
  std::string getSolution() const;

protected:
  std::vector<PhCalibrationBoard> boardsToFind() const override;
};
