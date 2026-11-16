#include "resource/calibration/PhScanSurfaceResource.hpp"

#include "calibration/PhScanReconstruction.hpp"
#include "core/PhMesh3d.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCameraPairCalibratorResource.hpp"
#include "resource/calibration/PhProjectorCalibratorResource.hpp"
#include "resource/calibration/PhStructuredLightResource.hpp"

#include <algorithm>
#include <format>
#include <mutex>

struct PhScanSurfaceResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhStructuredLightResource> scanner;
  PhRef<PhProjectorCalibratorResource> calibrator;
  PhRef<PhCameraPairCalibratorResource> pair;
  PhScanSurfaceOptions options;
  PhProjectionSamples samples;
  PhCameraIntrinsics camera;
  PhCameraIntrinsics projector;
  PhMatrix4f projectorFromCamera = PhMatrix4f::Identity();
  mutable PhStatus status;
};

PhScanSurfaceResource::PhScanSurfaceResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Not built.");
}

PhScanSurfaceResource::~PhScanSurfaceResource() = default;

PhRef<PhStructuredLightResource>
PhScanSurfaceResource::getStructuredLight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scanner;
}
void PhScanSurfaceResource::setStructuredLight(
    PhRef<PhStructuredLightResource> scanner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->scanner = std::move(scanner);
  }
  notifyPropertyChanged("structuredLight");
}

PhRef<PhProjectorCalibratorResource>
PhScanSurfaceResource::getProjectorCalibrator() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->calibrator;
}
void PhScanSurfaceResource::setProjectorCalibrator(
    PhRef<PhProjectorCalibratorResource> calibrator) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->calibrator = std::move(calibrator);
  }
  notifyPropertyChanged("projectorCalibrator");
}

float PhScanSurfaceResource::getTolerance() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->options.tolerance;
}
void PhScanSurfaceResource::setTolerance(float pixels) {
  pixels = std::max(pixels, 0.05f);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->options.tolerance == pixels)
      return;
    _impl->options.tolerance = pixels;
  }
  regenerate();
  notifyPropertyChanged("tolerance");
}

float PhScanSurfaceResource::getEdgeLimit() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->options.edgeLimit;
}
void PhScanSurfaceResource::setEdgeLimit(float times) {
  times = std::max(times, 1.0f);
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->options.edgeLimit == times)
      return;
    _impl->options.edgeLimit = times;
  }
  regenerate();
  notifyPropertyChanged("edgeLimit");
}

// What Build keeps: set by loading, which regenerates once when it is done.
PhProjectionSamples PhScanSurfaceResource::getSamples() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->samples;
}
void PhScanSurfaceResource::setSamples(const PhProjectionSamples &samples) {
  std::lock_guard lock(_impl->mutex);
  _impl->samples = samples;
}
PhCameraIntrinsics PhScanSurfaceResource::getCameraLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->camera;
}
void PhScanSurfaceResource::setCameraLens(const PhCameraIntrinsics &lens) {
  std::lock_guard lock(_impl->mutex);
  _impl->camera = lens;
}
PhCameraIntrinsics PhScanSurfaceResource::getProjectorLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->projector;
}
void PhScanSurfaceResource::setProjectorLens(const PhCameraIntrinsics &lens) {
  std::lock_guard lock(_impl->mutex);
  _impl->projector = lens;
}
std::vector<float> PhScanSurfaceResource::getProjectorFromCamera() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<float> values(16);
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      values[static_cast<size_t>(r * 4 + c)] = _impl->projectorFromCamera(r, c);
  return values;
}
void PhScanSurfaceResource::setProjectorFromCamera(
    const std::vector<float> &values) {
  if (values.size() != 16)
    return;
  std::lock_guard lock(_impl->mutex);
  for (int r = 0; r < 4; ++r)
    for (int c = 0; c < 4; ++c)
      _impl->projectorFromCamera(r, c) = values[static_cast<size_t>(r * 4 + c)];
}

bool PhScanSurfaceResource::build() {
  PhRef<PhStructuredLightResource> scannerRef;
  PhRef<PhProjectorCalibratorResource> calibratorRef;
  PhRef<PhCameraPairCalibratorResource> pairRef;
  {
    std::lock_guard lock(_impl->mutex);
    scannerRef = _impl->scanner;
    calibratorRef = _impl->calibrator;
    pairRef = _impl->pair;
  }
  const auto fail = [this](PhDiagnostic why) {
    _impl->status.report(std::move(why));
    return false;
  };

  PhProjectionSamples samples;
  PhCameraIntrinsics camera;
  PhCameraIntrinsics second;
  PhMatrix4f secondFromCamera;
  if (auto *pair = pairRef.get()) {
    // Between the two cameras: the second stands for the projector.
    if (!pair->hasSolution())
      return fail(PhDiagnostic::info(
          "The Camera Pair Calibrator has no solution: solve it "
          "first."));
    samples = pair->getCrossedSamples();
    camera = pair->getFirstIntrinsics();
    second = pair->getSecondIntrinsics();
    secondFromCamera = pair->getSecondFromFirst();
  } else {
    auto *scanner = scannerRef.get();
    auto *calibrator = calibratorRef.get();
    if (!scanner || !calibrator)
      return fail(PhDiagnostic::info(
          "Choose a Structured Light asset and the Projector "
          "Calibrator of its camera and projector, or a Camera Pair "
          "Calibrator."));
    samples = scanner->getSamples();
    if (!samples.isValid())
      return fail(PhDiagnostic::info(
          "The Structured Light asset has no scan: scan first."));
    if (!calibrator->hasSolution())
      return fail(PhDiagnostic::info(
          "The Projector Calibrator has no solution: solve it first."));
    camera = calibrator->getCameraIntrinsics(samples.width, samples.height);
    if (!camera.isValid())
      return fail(PhDiagnostic::info(
          "The camera's lens is not known: solve it with a Lens "
          "Calibrator, and choose that in the Projector Calibrator."));
    second = calibrator->getIntrinsics();
    secondFromCamera = calibrator->getOpticalFromCamera();
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->samples = samples;
    _impl->camera = camera;
    _impl->projector = second;
    _impl->projectorFromCamera = secondFromCamera;
  }
  regenerate();
  notifyPropertyChanged("samples");
  return getMesh()->getIndexCount() > 0;
}

PhRef<PhCameraPairCalibratorResource>
PhScanSurfaceResource::getCameraPair() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pair;
}
void PhScanSurfaceResource::setCameraPair(
    PhRef<PhCameraPairCalibratorResource> pair) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->pair = std::move(pair);
  }
  notifyPropertyChanged("cameraPair");
}

PhDiagnostic PhScanSurfaceResource::getStatus() const {
  return _impl->status.get();
}

std::shared_ptr<PhMesh3d> PhScanSurfaceResource::buildGeometry() const {
  PhProjectionSamples samples;
  PhCameraIntrinsics camera;
  PhCameraIntrinsics projector;
  PhMatrix4f pose;
  PhScanSurfaceOptions options;
  {
    std::lock_guard lock(_impl->mutex);
    samples = _impl->samples;
    camera = _impl->camera;
    projector = _impl->projector;
    pose = _impl->projectorFromCamera;
    options = _impl->options;
  }
  if (!samples.isValid()) {
    _impl->status.info("Not built.");
    return nullptr;
  }
  const PhScanSurface surface =
      phReconstructScan(samples, camera, projector, pose, options);
  auto mesh =
      surface.error.empty() ? phScanSurfaceMesh(surface, options) : nullptr;
  if (!surface.error.empty())
    _impl->status.error("Could not build: " + surface.error + ".");
  else if (!mesh)
    _impl->status.warning(std::format(
        "{} places, but none are neighbours close enough to join: raise the "
        "Edge Limit.",
        surface.triangulated));
  else
    _impl->status.ok(std::format(
        "{} places within {:.2f} px (rms), {} beyond the tolerance; {} "
        "triangles.",
        surface.triangulated, surface.rms, surface.refused,
        mesh->getIndexCount() / 3));
  return mesh;
}

PH_REGISTRATION {
  PhType<PhScanSurfaceResource>("ScanSurfaceResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhPrimitiveMesh3dResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "scan")
      .type_meta("label", std::string("Scan Surface"))
      .property("structuredLight", &PhScanSurfaceResource::getStructuredLight,
                &PhScanSurfaceResource::setStructuredLight)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description, "The scan of the surface.")
      .property("projectorCalibrator",
                &PhScanSurfaceResource::getProjectorCalibrator,
                &PhScanSurfaceResource::setProjectorCalibrator)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "What relates the scan's camera and the projector: solved with "
            "boards, or from the scan itself (Solve From Scan).")
      .property("cameraPair", &PhScanSurfaceResource::getCameraPair,
                &PhScanSurfaceResource::setCameraPair)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Or two cameras that watched the scan, related by their pair: "
            "the surface is triangulated between them, and the projector "
            "needs no calibration. Taken before the two above.")
      .property("tolerance", &PhScanSurfaceResource::getTolerance,
                &PhScanSurfaceResource::setTolerance)
      .meta(PhMeta::Min, 0.05f)
      .meta(PhMeta::Step, 0.1f)
      .meta(PhMeta::Description,
            "Pixels a place may land from what the camera and the projector "
            "each saw, and still count.")
      .property("edgeLimit", &PhScanSurfaceResource::getEdgeLimit,
                &PhScanSurfaceResource::setEdgeLimit)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Step, 0.5f)
      .meta(PhMeta::Description,
            "How many times further apart than usual two neighbouring places "
            "may be and still be joined: further is taken for the edge of one "
            "thing in front of another.")
      .property("samples", &PhScanSurfaceResource::getSamples,
                &PhScanSurfaceResource::setSamples)
      .meta(PhMeta::EditorVisible, false)
      .property("cameraLens", &PhScanSurfaceResource::getCameraLens,
                &PhScanSurfaceResource::setCameraLens)
      .meta(PhMeta::EditorVisible, false)
      .property("projectorLens", &PhScanSurfaceResource::getProjectorLens,
                &PhScanSurfaceResource::setProjectorLens)
      .meta(PhMeta::EditorVisible, false)
      .property("projectorFromCamera",
                &PhScanSurfaceResource::getProjectorFromCamera,
                &PhScanSurfaceResource::setProjectorFromCamera)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("status", &PhScanSurfaceResource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("build", &PhScanSurfaceResource::build)
      .meta(PhMeta::AssetAction, "Build")
      .meta(PhMeta::Description,
            "Takes the scan and the calibration as they are now, and makes the "
            "surface from them.");
}
