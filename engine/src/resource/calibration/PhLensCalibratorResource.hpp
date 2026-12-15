#pragma once

#include "calibration/PhCalibration.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhCalibrationBoardResource;
class PhLensResource;

// Calibrating a camera's lens, as a device: it looks through a camera at a
// calibration board, and what it sees comes out of its "Annotated" sensor, so
// any Media Player shows it and a scene needs nothing special. A net over the
// board, and the frame of the picture in the colour of what it makes of it.
// Capture what you want counted (or leave autoCapture on and move the board
// about), then solve.
//
// The views are saved with the asset: a lens can be solved again with other
// settings without shooting it again. The answer is ordinary data, which its
// last step puts on a camera (PhApplyCalibrationCommand) or into a Lens asset,
// so nothing in the show refers to this asset afterwards.
class PH_API PhLensCalibratorResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhLensCalibratorResource();
  ~PhLensCalibratorResource() override;

  PhRef<PhSensorSourceResource> getCamera() const;
  void setCamera(PhRef<PhSensorSourceResource> camera);
  // The camera's Camera sensor; empty, its first.
  const std::string &getSensor() const;
  void setSensor(const std::string &name);
  std::string getSensorListStr() const;
  PhRef<PhCalibrationBoardResource> getBoard() const;
  void setBoard(PhRef<PhCalibrationBoardResource> board);

  // Where Add To Lens puts the solution: which lens, and where its rings were
  // for these views.
  PhRef<PhLensResource> getLens() const;
  void setLens(PhRef<PhLensResource> lens);
  float getLensZoom() const;
  void setLensZoom(float zoom);
  float getLensFocus() const;
  void setLensFocus(float focus);
  bool addToLens();

  PhLensModel getModel() const;
  void setModel(PhLensModel model);
  bool getFixPrincipalPoint() const;
  void setFixPrincipalPoint(bool fix);
  bool getFixAspectRatio() const;
  void setFixAspectRatio(bool fix);
  bool getZeroTangent() const;
  void setZeroTangent(bool zero);
  // Takes a view by itself when the board holds still somewhere new.
  bool getAutoCapture() const;
  void setAutoCapture(bool capture);
  // Shows the picture with the solved lens taken out instead of the annotated
  // one: lines in the world that come out straight, out to the corners, are how
  // to see that a solution is good.
  bool getShowUndistorted() const;
  void setShowUndistorted(bool show);
  // The fewest corners a view has to show to count.
  int getMinCorners() const;
  void setMinCorners(int corners);

  std::vector<PhBoardView> getViews() const;
  void setViews(const std::vector<PhBoardView> &views);
  PhCameraIntrinsics getIntrinsics() const;
  void setIntrinsics(const PhCameraIntrinsics &intrinsics);
  bool hasSolution() const;
  double getRms() const;
  void setRms(double rms);

  // Counts what is in view now. False, with the status saying why, when there
  // is not enough of a board or the picture has changed size.
  bool capture();
  // Solves on its own thread: the status says when it is done.
  void solve();
  // The same, here. True when solved.
  bool solveAndWait();
  bool isSolving() const;
  // Drops the view the last solution fitted worst, and solves again.
  void removeWorstView();
  // Each view's error as last solved, in pixels.
  std::vector<double> getViewErrors() const;
  void clearViews();

  // Where the camera is relative to the board in view now, through `intrinsics`
  // (scaled to the picture, if it has another size).
  PhPoseSolution solveBoardPose(const PhCameraIntrinsics &intrinsics) const;

  // The answer, as numbers to read.
  std::string getSolution() const;
  int getViewCount() const;
  // How much of the picture the captured corners have covered, 0 to 1: the
  // corners of the frame are where a lens bends most, and a lens never shown
  // them is only a guess there.
  float getCoverage() const;
  // Corners of the board in view now.
  int getCornersInView() const;
  // What the frame of the Annotated picture says: "None", no board; "Part", too
  // little of it; "Known", this view is already taken; "New", hold it there.
  std::string getBoardSeen() const;

  std::vector<PhProcedureStep> getSteps() const override;

protected:
  void onEnable() override;
  void onDisable() override;
};
