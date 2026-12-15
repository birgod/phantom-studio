#pragma once

#include "resource/calibration/PhBoardCalibratorResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhLensResource;

// One stop of a sweep: what was seen, and where the rings were.
struct PH_API PhZoomStopView {
  PhBoardView board;
  float zoom = 0.0f;
  float focus = 0.0f;
  bool operator==(const PhZoomStopView &) const = default;
};

// Fills a Lens asset by turning its rings: the camera on a tripod, a board in
// view and tilted, and the lens known at one position (a Lens Calibrator
// there). Stops are taken as the ring comes to rest, and each is solved against
// that one (phSolveZoomStop), so nobody has to wave a board about at every
// stop.
//
// The camera has to stay put from the first stop to the last: a stop whose
// corners do not fit says so and is left out.
class PH_API PhZoomSweepCalibratorResource : public PhBoardCalibratorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhZoomSweepCalibratorResource();
  ~PhZoomSweepCalibratorResource() override;

  std::vector<PhProcedureStep> getSteps() const override;

  PhRef<PhCalibrationBoardResource> getBoard() const;
  void setBoard(PhRef<PhCalibrationBoardResource> board);
  // What says where the rings are.
  PhRef<PhSensorSourceResource> getEncoder() const;
  void setEncoder(PhRef<PhSensorSourceResource> device);
  const std::string &getEncoderSensor() const;
  void setEncoderSensor(const std::string &name);
  std::string getEncoderSensorListStr() const;
  // The Lens asset the answers go into.
  PhRef<PhLensResource> getLens() const;
  void setLens(PhRef<PhLensResource> lens);

  bool getAutoCapture() const;
  void setAutoCapture(bool on);
  // How far along a ring from the last stop before the next (0 to 1).
  float getStopSpacing() const;
  void setStopSpacing(float spacing);
  // How long a ring has to rest (seconds): the encoder and the picture are not
  // taken at quite one moment, and a moving ring's stop is no stop.
  float getRestSeconds() const;
  void setRestSeconds(float seconds);
  int getMinCorners() const;
  void setMinCorners(int corners);
  // How far forward of the camera's node the picture is seen from at the known
  // stop. The rest are measured from there.
  float getBaseNodalOffset() const;
  void setBaseNodalOffset(float metres);

  std::vector<PhZoomStopView> getViews() const;
  void setViews(const std::vector<PhZoomStopView> &views);
  int getViewCount() const;
  std::string getSolution() const;

  // This position, now, whether it has come to rest or not.
  bool capture();
  // A stop at rings said by whoever calls: for a lens with no encoder, by
  // script.
  bool captureAt(float zoom, float focus);
  void clearViews();
  // Solves every stop and adds them to the Lens asset.
  bool solve();
  // Stops solved by the last solve, and left out of it.
  int getStopsSolved() const;
  int getStopsLeftOut() const;

protected:
  void onEnable() override;
  void onDisable() override;
  std::vector<PhCalibrationBoard> boardsToFind() const override;
  void pictureSeen() override;
};
