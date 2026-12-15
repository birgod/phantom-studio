#pragma once

#include "resource/calibration/PhBoardCalibratorResource.hpp"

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
// Or with no board at all (solveFromScan): one scan of something with depth --
// a corner, a set, a dome -- is two views of the same places, the camera's and
// the projector's, and two views say how they stand to each other. The
// distance between the camera's lens and the projector's is measured and given
// (baseline), since nothing seen says how big anything is. The projector's
// focal length and its shift up and down are solved unless given; where the
// projector stands straight above or below the camera they cannot be, and it
// says so.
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

  std::vector<PhProcedureStep> getSteps() const override;

  PhRef<PhCalibrationBoardResource> getPrintedBoard() const;
  void setPrintedBoard(PhRef<PhCalibrationBoardResource> board);
  PhRef<PhCalibrationBoardResource> getProjectedBoard() const;
  void setProjectedBoard(PhRef<PhCalibrationBoardResource> board);
  PhRef<PhStructuredLightResource> getStructuredLight() const;
  void setStructuredLight(PhRef<PhStructuredLightResource> scanner);
  // The fewest corners of each board a view has to show.
  int getMinCorners() const;
  void setMinCorners(int corners);

  std::vector<PhProjectorView> getViews() const;
  void setViews(const std::vector<PhProjectorView> &views);
  int getViewCount() const;

  // Works out how the projector's lens bends too, radially (k1 and k2), which
  // its light and the picture rendered for it then draw.
  bool getSolveDistortion() const;
  void setSolveDistortion(bool solve);

  bool capture();
  // Scans, on the scan's own thread, and takes what it finds as a view. The
  // status says how it went. False if it could not start.
  bool scanView();
  void clearViews();
  bool solve();
  // Drops the view the last solution fitted worst, and solves again.
  void removeWorstView();
  // Each view's error as last solved, in pixels; -1 for one not used.
  std::vector<double> getViewErrors() const;

  // For Solve From Scan. Metres between the camera's lens and the projector's.
  float getBaseline() const;
  void setBaseline(float metres);
  // The projector's throw ratio, its throw distance over its picture's width.
  // Zero solves it.
  float getThrowRatio() const;
  void setThrowRatio(float ratio);
  // The projector's lens shift, as a share of half its picture. Across is
  // taken as given; up and down too unless solveShift.
  PhVector2f getLensShift() const;
  void setLensShift(const PhVector2f &shift);
  bool getSolveShift() const;
  void setSolveShift(bool solve);
  // Solves from the Structured Light asset's last scan alone.
  bool solveFromScan();

  bool hasSolution() const;
  PhCameraIntrinsics getIntrinsics() const;
  // Where the projector is: optical frame of the camera -> its own.
  PhMatrix4f getOpticalFromCamera() const;
  // The camera's lens, for a picture of this size.
  PhCameraIntrinsics getCameraIntrinsics(int width, int height) const;
  double getRms() const;
  std::string getSolution() const;

protected:
  std::vector<PhCalibrationBoard> boardsToFind() const override;
};
