#pragma once

#include "calibration/PhGrayCode.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhCameraIntrinsics.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPrimitiveMesh3dResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhCameraPairCalibratorResource;
class PhProjectorCalibratorResource;
class PhStructuredLightResource;

// The surface a projector lights, as a mesh, from a scan and the calibration of
// the camera that took it and the projector: a dome, a set or a building as it
// is, with no board on it and no model made beforehand. It is what Place From
// Scan and Bake Scan To UV take for a room's model, and what 3D content is put
// on to be thrown back onto the real thing.
//
// Or from two cameras that watched one scan (a Camera Pair Calibrator): the
// surface is then triangulated between the cameras, in the first one's place,
// and the projector only has to light it.
//
// Build takes the scan and the solution as they are now and keeps them, so the
// mesh is the same when the project is opened again, whatever has been scanned
// or solved since. The mesh is in the camera's place: put the Mesh Renderer on
// a node where the scene's camera is (its eye, if it has a Lens).
class PH_API PhScanSurfaceResource : public PhPrimitiveMesh3dResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhScanSurfaceResource();
  ~PhScanSurfaceResource() override;

  PhRef<PhStructuredLightResource> structuredLight() const;
  void setStructuredLight(PhRef<PhStructuredLightResource> scanner);
  PhRef<PhProjectorCalibratorResource> projectorCalibrator() const;
  void setProjectorCalibrator(PhRef<PhProjectorCalibratorResource> calibrator);
  // Or two cameras that watched the scan: triangulated between them, and the
  // projector needs no calibration. Taken before the two above.
  PhRef<PhCameraPairCalibratorResource> cameraPair() const;
  void setCameraPair(PhRef<PhCameraPairCalibratorResource> pair);

  float tolerance() const;
  void setTolerance(float pixels);
  float edgeLimit() const;
  void setEdgeLimit(float times);

  // What was taken at the last Build.
  PhProjectionSamples samples() const;
  void setSamples(const PhProjectionSamples &samples);
  PhCameraIntrinsics cameraLens() const;
  void setCameraLens(const PhCameraIntrinsics &lens);
  PhCameraIntrinsics projectorLens() const;
  void setProjectorLens(const PhCameraIntrinsics &lens);
  // projectorFromCamera, the 16 values along the rows.
  std::vector<float> projectorFromCamera() const;
  void setProjectorFromCamera(const std::vector<float> &values);

  // Takes the scan and the calibrator's solution, and makes the mesh. The
  // status says how it went.
  bool build();
  PhDiagnostic status() const;

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};
