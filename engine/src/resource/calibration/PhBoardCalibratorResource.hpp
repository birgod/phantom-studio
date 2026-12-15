#pragma once

#include "calibration/PhCalibration.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhCalibrationBoardResource;
class PhLensCalibratorResource;

// What the calibrators that relate a camera to something else share: a camera
// and what its lens is, watching for boards frame by frame, with what it finds
// drawn on an "Annotated" sensor. Each kind says which boards it looks for and
// what a view of them is worth.
//
// A view is captured by hand: these need the board and whatever it is being
// related to held still together, which only the person holding them knows.
class PH_API PhBoardCalibratorResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhBoardCalibratorResource();
  ~PhBoardCalibratorResource() override;

  PhRef<PhSensorSourceResource> getCamera() const;
  void setCamera(PhRef<PhSensorSourceResource> camera);
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;
  // Where the camera's lens comes from: what this solved. With none, what its
  // sensor says of itself.
  PhRef<PhLensCalibratorResource> getLensCalibrator() const;
  void setLensCalibrator(PhRef<PhLensCalibratorResource> calibrator);

  // Pictures looked at so far: for whoever has to wait for one to be seen.
  uint64_t getPicturesSeen() const;

protected:
  void onEnable() override;
  void onDisable() override;

  // The boards to look for, in the order of what comes back. Any thread.
  virtual std::vector<PhCalibrationBoard> boardsToFind() const = 0;
  // Something new was seen, on the worker. For keeping up with another device.
  virtual void pictureSeen() {}
  // What is in view now, one to a board. Empty before a picture has been seen.
  std::vector<PhBoardDetection> detections() const;
  // The camera's lens for a picture of this size. Invalid when nothing says.
  PhCameraIntrinsics cameraLens(int width, int height) const;
  // Puts a sentence in the status, and it stays until the next.
  void say(PhDiagnostic diagnostic);
};
