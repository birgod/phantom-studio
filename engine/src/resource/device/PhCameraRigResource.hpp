#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

// Cameras fixed together looking outwards, as one camera that sees all around:
// the "Panorama" sensor is their pictures laid into one, for a Media Player, a
// texture for an environment, a recording, or anything else that takes a
// camera.
//
// Choose the cameras and each one's lens (a Lens Calibrator, or what the camera
// says of itself where the list has no entry), point the rig at something with
// detail in every overlap, hold it still, Capture and Solve. With a Calibration
// Board chosen it is the board's corners that are compared, for overlaps too
// narrow to find much in: move the board through each and Capture each time.
//
// Only how the cameras are turned is solved. They do not share one point, so
// near things do not line up however well it is solved, which is parallax and
// the first thing a real rig will show: the seams are clean for what is as far
// as what it was solved on.
class PH_API PhCameraRigResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhCameraRigResource();
  ~PhCameraRigResource() override;

  std::vector<std::shared_ptr<PhSensorSourceResource>> getCameras() const;
  void setCameras(
      const std::vector<std::shared_ptr<PhSensorSourceResource>> &cameras);
  std::vector<std::shared_ptr<PhLensCalibratorResource>> getLenses() const;
  void setLenses(
      const std::vector<std::shared_ptr<PhLensCalibratorResource>> &lenses);
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;

  PhRef<PhCalibrationBoardResource> getBoard() const;
  void setBoard(PhRef<PhCalibrationBoardResource> board);
  float getTolerance() const;
  void setTolerance(float degrees);

  PhEnvironmentLayout getLayout() const;
  void setLayout(PhEnvironmentLayout layout);
  int getOutputHeight() const;
  void setOutputHeight(int pixels);
  // Euler degrees, as a node's rotation has them.
  PhVector3f getOrientation() const;
  void setOrientation(const PhVector3f &degrees);
  float getMaxAngle() const;
  void setMaxAngle(float degrees);
  float getSeamSharpness() const;
  void setSeamSharpness(float sharpness);
  bool getMatchExposure() const;
  void setMatchExposure(bool match);

  // What was captured: for each place, the two cameras and the pixel in each.
  std::vector<float> getMatches() const;
  void setMatches(const std::vector<float> &matches);
  // Width and height of each camera's picture when captured.
  std::vector<int> getPictureSizes() const;
  void setPictureSizes(const std::vector<int> &sizes);
  // w, x, y, z of each camera (rig from camera), the first camera's frame being
  // the rig's. Empty until solved.
  std::vector<float> getRotations() const;
  void setRotations(const std::vector<float> &rotations);

  // On a thread of their own, the status saying how it went; `done`, if given,
  // is called there with whether it worked. False if one is already under way.
  bool capture(std::function<void(bool)> done = {});
  bool solve(std::function<void(bool)> done = {});
  void startCapture() { capture(); }
  void startSolve() { solve(); }
  // The same, here. True when it worked.
  bool captureAndWait();
  bool solveAndWait();
  void clearCaptures();
  bool isBusy() const;
  bool isSolved() const;

  // What came of each overlap in the last solve, a line each.
  std::string getReport() const;
  float getRmsDegrees() const;

protected:
  void onEnable() override;
  void onDisable() override;
};
