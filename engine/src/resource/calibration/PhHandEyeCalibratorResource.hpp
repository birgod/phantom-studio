#pragma once

#include "math/PhQuaternion.hpp"
#include "math/PhVector.hpp"
#include "resource/calibration/PhBoardCalibratorResource.hpp"

// One view: where the carrier was, and what the camera saw of the board.
struct PH_API PhHandEyeView {
  PhBoardView board;
  PhVector3f position = PhVector3f::Zero();
  PhQuaternionf rotation = PhQuaternionf::Identity();
  bool operator==(const PhHandEyeView &) const = default;
};

// Where a camera is on what carries it: a tracked head's reference point (FreeD
// says where that is, and not where the lens is), a robot's hand. Stand a board
// still, and show it to the camera from several places, turning about different
// axes. The carrier's pose comes from a device's Pose sensor, or is handed in
// with each view by whatever knows it (captureAt).
//
// The answer is where the camera's node goes under the node that follows the
// carrier (PhPlaceCameraOnCarrierCommand).
class PH_API PhHandEyeCalibratorResource : public PhBoardCalibratorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhHandEyeCalibratorResource();
  ~PhHandEyeCalibratorResource() override;

  std::vector<PhProcedureStep> getSteps() const override;

  PhRef<PhCalibrationBoardResource> getBoard() const;
  void setBoard(PhRef<PhCalibrationBoardResource> board);
  PhRef<PhSensorSourceResource> getTracker() const;
  void setTracker(PhRef<PhSensorSourceResource> tracker);
  const std::string &getPoseSensor() const;
  void setPoseSensor(const std::string &name);
  std::string getPoseSensorListStr() const;
  int getMinCorners() const;
  void setMinCorners(int corners);

  std::vector<PhHandEyeView> getViews() const;
  void setViews(const std::vector<PhHandEyeView> &views);
  int getViewCount() const;

  // Counts what is in view now, with the carrier where its sensor says.
  bool capture();
  // The same, with the carrier here: in the scene's axes, as a Pose sensor is.
  bool captureAt(const PhVector3f &position, const PhQuaternionf &rotation);
  void clearViews();
  bool solve();
  bool hasSolution() const;
  // The camera's node under the carrier's, in the scene's axes.
  PhMatrix4f getCameraInCarrier() const;
  // Where the board stood, in the carrier's space and the scene's axes: what
  // lines that space up with the scene.
  PhMatrix4f getBoardInBase() const;
  // Pixels: how far from where they were seen the board's corners land.
  double getRms() const;
  std::string getSolution() const;

protected:
  std::vector<PhCalibrationBoard> boardsToFind() const override;
  void onEnable() override;
  void onDisable() override;
};
