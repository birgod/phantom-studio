#pragma once

#include "PhBoardCalibratorResource.hpp"

class PhStructuredLightResource;

// One view of one flat surface: a printed board, and what the projector puts on
// it: either a projected board, or what a scan found of it, as camera x, y and
// projector u, v of each point.
struct PH_API PhProjectorView {
  PhBoardView printed;
  PhBoardView projected;
  std::vector<float> scanned;
  int scanWidth = 0;
  int scanHeight = 0;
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
// Or it is scanned with a Structured Light asset (scanView): no board to show,
// and thousands of points on the printed board rather than some dozens beside
// it. It takes longer, and the surface has to hold still through the scan.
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
  PhSharedRef<PhStructuredLightResource> getStructuredLight() const;
  void setStructuredLight(PhSharedRef<PhStructuredLightResource> scanner);
  // The fewest corners of each board a view has to show.
  int getMinCorners() const;
  void setMinCorners(int corners);

  std::vector<PhProjectorView> getViews() const;
  void setViews(const std::vector<PhProjectorView> &views);
  int getViewCount() const;

  bool capture();
  // Scans, on the scan's own thread, and takes what it finds as a view. The
  // status says how it went. False if it could not start.
  bool scanView();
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
