#pragma once

#include "calibration/PhGrayCode.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "resource/procedure/PhProcedureResource.hpp"

#include <memory>
#include <string>

class PhLensCalibratorResource;
class PhStructuredLightResource;

// Two cameras related with no board: both watched one scan (the Structured
// Light asset's camera and one of its Other Cameras), so a projector pixel both
// saw is one place seen by both, and every place lit is a pair. The projector
// needs no calibration, only to light something with depth -- a corner, a
// set; a flat wall says nothing of where they are.
//
// Each camera's lens is known (a Lens Calibrator each). The distance between
// their lenses is measured and given (baseline): nothing seen says how big
// anything is. The answer is where the second camera is from the first, which
// a camera takes with Place From Pair, and what a Scan Surface triangulates
// between them.
class PH_API PhCameraPairCalibratorResource : public PhProcedureResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhCameraPairCalibratorResource();
  ~PhCameraPairCalibratorResource() override;

  std::vector<PhProcedureStep> steps() const override;

  PhRef<PhStructuredLightResource> structuredLight() const;
  void setStructuredLight(PhRef<PhStructuredLightResource> scanner);
  // Which of the scan's Other Cameras is the second, from 1.
  int secondCamera() const;
  void setSecondCamera(int camera);
  PhRef<PhLensCalibratorResource> firstLens() const;
  void setFirstLens(PhRef<PhLensCalibratorResource> lens);
  PhRef<PhLensCalibratorResource> secondLens() const;
  void setSecondLens(PhRef<PhLensCalibratorResource> lens);
  float baseline() const;
  void setBaseline(float metres);

  bool solve();
  bool hasSolution() const;
  // Optical frame of the first camera -> the second's.
  PhMatrix4f secondFromFirst() const;
  // The lenses and the pairs as they were solved: a scan of the first camera
  // whose "projector" is the second.
  PhCameraIntrinsics firstIntrinsics() const;
  PhCameraIntrinsics secondIntrinsics() const;
  PhProjectionSamples crossedSamples() const;
  double rms() const;
  std::string solution() const;
};
