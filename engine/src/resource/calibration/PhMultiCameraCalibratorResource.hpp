#pragma once

#include "calibration/PhCalibration.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhCalibrationBoardResource;
class PhLensCalibratorResource;

// Several cameras related by a board they see together: where each is from the
// first, as ProCamCalib and OpenCV's stereoCalibrate do. Choose the cameras and
// each one's lens (a Lens Calibrator, solved first), hold the board where two
// or more see it, and Capture; move it, and again. A camera need not see the
// board with the first, only with one that is joined to the first.
//
// Solve fits every place and every camera at once: each corner's pixel in
// each camera. The lenses are held as their calibrators have them. A camera
// takes its place with Place From Multi-Camera.
//
// The picture shows each camera, edged green while it sees the board.
class PH_API PhMultiCameraCalibratorResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMultiCameraCalibratorResource();
  ~PhMultiCameraCalibratorResource() override;

  std::vector<PhProcedureStep> steps() const override;

  std::vector<std::shared_ptr<PhSensorSourceResource>> cameras() const;
  void
  setCameras(const std::vector<std::shared_ptr<PhSensorSourceResource>> &all);
  // Each camera's lens, in the same order.
  std::vector<std::shared_ptr<PhLensCalibratorResource>> lenses() const;
  void setLenses(
      const std::vector<std::shared_ptr<PhLensCalibratorResource>> &lenses);
  // Which picture of each camera. Empty is its first.
  const std::string &sensor() const;
  void setSensor(const std::string &name);
  PhRef<PhCalibrationBoardResource> board() const;
  void setBoard(PhRef<PhCalibrationBoardResource> board);
  // The fewest corners a camera has to see for its picture to count.
  int minCorners() const;
  void setMinCorners(int corners);

  std::vector<PhCameraGroupView> views() const;
  void setViews(const std::vector<PhCameraGroupView> &views);
  int viewCount() const;

  // On its own thread: the status says how it went.
  bool capture(std::function<void(bool)> done = {});
  void startCapture() { capture(); }
  bool captureAndWait();
  bool solve();
  // Drops the place the last solution fitted worst, and solves again.
  void removeWorstView();
  void clearViews();

  bool hasSolution() const;
  // Optical frame of the first camera -> camera `camera`'s, from 0.
  PhMatrix4f getFromFirst(int camera) const;
  // What was solved, saved: 16 numbers a camera.
  std::vector<float> placements() const;
  void setPlacements(const std::vector<float> &values);
  double rms() const;
  void setRms(double rms);
  // Each camera's and each place's error, in pixels, as last solved.
  std::vector<double> cameraErrors() const;
  std::vector<double> viewErrors() const;
  // Which of the lenses this one is, from 0; -1 for none of them.
  int indexOfLens(const PhLensCalibratorResource *lens) const;

  std::string solution() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
