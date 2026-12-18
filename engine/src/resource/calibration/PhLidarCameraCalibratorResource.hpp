#pragma once

#include "math/PhVector.hpp"
#include "resource/calibration/PhBoardCalibratorResource.hpp"

// One view: the board as a plane, seen by each.
struct PH_API PhLidarCameraView {
  PhBoardView board;
  PhVector3f normal = PhVector3f(0.0f, 0.0f, 1.0f); // in the scanner's frame
  float distance = 0.0f;
  bool operator==(const PhLidarCameraView &) const = default;
};

// Where a 3D scanner is relative to a camera. They share no feature they can
// both name, but both see a board's face: the camera knows it from its corners,
// the scanner from the points on it. Faces at three or more attitudes fix the
// two together. Hold the board where nothing else is in the Region, and tilt it
// up and down as well as side to side.
//
// A scanner's beams are rings, not a picture: a board too small or too far away
// catches too few, and the plane is then a guess.
class PH_API PhLidarCameraCalibratorResource
    : public PhBoardCalibratorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhLidarCameraCalibratorResource();
  ~PhLidarCameraCalibratorResource() override;

  std::vector<PhProcedureStep> steps() const override;

  PhRef<PhCalibrationBoardResource> board() const;
  void setBoard(PhRef<PhCalibrationBoardResource> board);
  PhRef<PhSensorSourceResource> scanner() const;
  void setScanner(PhRef<PhSensorSourceResource> scanner);
  const std::string &pointSensor() const;
  void setPointSensor(const std::string &name);
  std::string pointSensorOptions() const;
  // The box to look for the board in, in the scanner's frame, in metres.
  PhVector3f regionMin() const;
  void setRegionMin(const PhVector3f &corner);
  PhVector3f regionMax() const;
  void setRegionMax(const PhVector3f &corner);
  // How far off the plane a point may be and still be on it, in metres. About
  // what the scanner's range noise is.
  float tolerance() const;
  void setTolerance(float metres);
  int minPoints() const;
  void setMinPoints(int points);
  int minCorners() const;
  void setMinCorners(int corners);

  std::vector<PhLidarCameraView> views() const;
  void setViews(const std::vector<PhLidarCameraView> &views);
  int viewCount() const;

  bool capture();
  void clearViews();
  bool solve();
  bool hasSolution() const;
  // The camera's optical frame <- the scanner's own frame.
  PhMatrix4f cameraFromScanner() const;
  // The same, for placing it: the device frame a scanner's node stands for.
  PhMatrix4f cameraFromDevice() const;
  double rms() const;
  std::string solution() const;

protected:
  std::vector<PhCalibrationBoard> boardsToFind() const override;
  void onEnable() override;
  void onDisable() override;
};
