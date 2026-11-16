#pragma once

#include "calibration/PhLensTable.hpp"
#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

// A lens as a project asset: what it does at each zoom and focus (PhLensTable).
// Cameras and projectors point at it, and read their optics off it at their own
// zoom and focus. A Lens Calibrator adds to it, one position at a time.
class PH_API PhLensResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhLensResource();
  ~PhLensResource() override;

  // A copy, safe from any thread. What it reads is what it was when asked.
  PhLensTable getTable() const;
  void setTable(const PhLensTable &table);

  // Safe from any thread.
  PhLensState evaluate(float zoom, float focus, float iris) const;
  PhCameraIntrinsics intrinsicsAt(float zoom, float focus) const;

  int getWidth() const;
  void setWidth(int width);
  int getHeight() const;
  void setHeight(int height);
  PhLensDistortion getDistortion() const;
  void setDistortion(PhLensDistortion model);
  std::vector<PhLensPoint> getPoints() const;
  void setPoints(const std::vector<PhLensPoint> &points);
  std::vector<PhLensCurvePoint> getFocusDistances() const;
  void setFocusDistances(const std::vector<PhLensCurvePoint> &curve);
  std::vector<PhLensCurvePoint> getApertures() const;
  void setApertures(const std::vector<PhLensCurvePoint> &curve);

  // A measurement at this zoom and focus: the frame and the distortion model
  // are the lens's own, so the first one sets them, and a later one of another
  // frame is scaled onto it. False when its distortion is of another model: the
  // numbers would mean something else.
  bool addMeasurement(float zoom, float focus,
                      const PhCameraIntrinsics &intrinsics,
                      float nodalOffset = 0.0f);

  int getPointCount() const;
  PhDiagnostic getStatus() const;
};
