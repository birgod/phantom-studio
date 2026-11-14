#include "PhCameraPairCalibratorResource.hpp"
#include "PhLensCalibratorResource.hpp"
#include "PhReflection.hpp"
#include "PhScanReconstruction.hpp"
#include "PhStructuredLightResource.hpp"
#include "PhTwoView.hpp"
#include <algorithm>
#include <format>
#include <mutex>

struct PhCameraPairCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhStructuredLightResource> scanner;
  int second = 1;
  PhRef<PhLensCalibratorResource> firstLens;
  PhRef<PhLensCalibratorResource> secondLens;
  float baseline = 0.0f;
  std::string status = "Not solved.";
  bool solved = false;
  PhMatrix4f secondFromFirst = PhMatrix4f::Identity();
  PhCameraIntrinsics first;
  PhCameraIntrinsics secondIntrinsics;
  PhProjectionSamples crossed;
  double rms = 0.0;
};

PhCameraPairCalibratorResource::PhCameraPairCalibratorResource()
    : _impl(std::make_shared<Impl>()) {}

PhCameraPairCalibratorResource::~PhCameraPairCalibratorResource() = default;

PhRef<PhStructuredLightResource>
PhCameraPairCalibratorResource::getStructuredLight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scanner;
}
void PhCameraPairCalibratorResource::setStructuredLight(
    PhRef<PhStructuredLightResource> scanner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->scanner = std::move(scanner);
  }
  notifyPropertyChanged("structuredLight");
}

int PhCameraPairCalibratorResource::getSecondCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->second;
}
void PhCameraPairCalibratorResource::setSecondCamera(int camera) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->second = std::max(camera, 1);
  }
  notifyPropertyChanged("secondCamera");
}

PhRef<PhLensCalibratorResource>
PhCameraPairCalibratorResource::getFirstLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->firstLens;
}
void PhCameraPairCalibratorResource::setFirstLens(
    PhRef<PhLensCalibratorResource> lens) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->firstLens = std::move(lens);
  }
  notifyPropertyChanged("firstLens");
}

PhRef<PhLensCalibratorResource>
PhCameraPairCalibratorResource::getSecondLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->secondLens;
}
void PhCameraPairCalibratorResource::setSecondLens(
    PhRef<PhLensCalibratorResource> lens) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->secondLens = std::move(lens);
  }
  notifyPropertyChanged("secondLens");
}

float PhCameraPairCalibratorResource::getBaseline() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->baseline;
}
void PhCameraPairCalibratorResource::setBaseline(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->baseline = std::max(metres, 0.0f);
  }
  notifyPropertyChanged("baseline");
}

bool PhCameraPairCalibratorResource::solve() {
  PhRef<PhStructuredLightResource> scannerRef;
  PhRef<PhLensCalibratorResource> firstRef;
  PhRef<PhLensCalibratorResource> secondRef;
  int second;
  float baseline;
  {
    std::lock_guard lock(_impl->mutex);
    scannerRef = _impl->scanner;
    firstRef = _impl->firstLens;
    secondRef = _impl->secondLens;
    second = _impl->second;
    baseline = _impl->baseline;
  }
  const auto say = [this](const std::string &text) {
    {
      std::lock_guard lock(_impl->mutex);
      _impl->status = text;
    }
    notifyPropertyChanged("status");
  };
  const auto fail = [&](const std::string &why) {
    say(why);
    return false;
  };
  auto *scanner = scannerRef.get();
  if (!scanner)
    return fail("Choose the Structured Light asset whose cameras these are.");
  if (!firstRef.get() || !firstRef->hasSolution() || !secondRef.get() ||
      !secondRef->hasSolution())
    return fail("Each camera's lens has to be known: choose a solved Lens "
                "Calibrator for each.");
  if (!(baseline > 0.0f))
    return fail("Measure the distance between the two cameras' lenses and "
                "give it as the Baseline: nothing seen says how big things "
                "are.");
  const PhProjectionSamples first = scanner->getSamplesOf(0);
  const PhProjectionSamples other = scanner->getSamplesOf(second);
  if (!first.isValid())
    return fail("The Structured Light asset has no scan: scan first.");
  if (!other.isValid())
    return fail(std::format(
        "The scan has nothing from other camera {}: add it to the Structured "
        "Light asset's Other Cameras and scan again.",
        second));
  const PhProjectionSamples crossed = phCrossScans(first, other);
  if (!crossed.isValid())
    return fail("The two cameras did not watch the same scan.");

  std::vector<PhVector2f> seen;
  std::vector<PhVector2f> seenToo;
  for (int row = 0; row < crossed.rows(); ++row)
    for (int column = 0; column < crossed.columns(); ++column) {
      const float *value =
          crossed.values.data() +
          (static_cast<size_t>(row) * crossed.columns() + column) * 2;
      if (value[0] < 0.0f)
        continue;
      seen.emplace_back(static_cast<float>(column * crossed.spacing),
                        static_cast<float>(row * crossed.spacing));
      seenToo.emplace_back(value[0], value[1]);
    }

  PhTwoViewOptions options;
  options.first = firstRef->getIntrinsics().resized(first.width, first.height);
  options.second =
      secondRef->getIntrinsics().resized(other.width, other.height);
  options.baseline = baseline;
  const PhTwoViewSolution solution = phSolveTwoViews(seen, seenToo, options);
  if (!solution.solved)
    return fail("Could not solve: " + solution.error + ".");
  {
    std::lock_guard lock(_impl->mutex);
    _impl->solved = true;
    _impl->secondFromFirst = solution.secondFromFirst;
    _impl->first = options.first;
    _impl->secondIntrinsics = options.second;
    _impl->crossed = crossed;
    _impl->rms = solution.rms;
  }
  say(std::format("Solved from {} of {} places seen by both, {:.3f} px.",
                  solution.inliers, solution.pairs, solution.rms));
  notifyPropertyChanged("solution");
  return true;
}

bool PhCameraPairCalibratorResource::hasSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solved;
}
PhMatrix4f PhCameraPairCalibratorResource::getSecondFromFirst() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->secondFromFirst;
}
PhCameraIntrinsics PhCameraPairCalibratorResource::getFirstIntrinsics() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->first;
}
PhCameraIntrinsics PhCameraPairCalibratorResource::getSecondIntrinsics() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->secondIntrinsics;
}
PhProjectionSamples PhCameraPairCalibratorResource::getCrossedSamples() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->crossed;
}
double PhCameraPairCalibratorResource::getRms() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rms;
}
std::string PhCameraPairCalibratorResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}
std::string PhCameraPairCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->solved)
    return {};
  const PhMatrix4f inFirst(_impl->secondFromFirst.inverse());
  return std::format("second camera from the first: ({:.3f}, {:.3f}, {:.3f}) m",
                     inFirst(0, 3), inFirst(1, 3), inFirst(2, 3));
}

std::vector<PhWorkflowStep> PhCameraPairCalibratorResource::getSteps() const {
  const bool setUp = getStructuredLight().get() && getFirstLens().get() &&
                     getSecondLens().get();
  return {
      {"setup",
       "Scan and Lenses",
       "A Structured Light scan both cameras read (its Other Cameras), the "
       "Lens Calibrator of each and how far apart they are.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"solve",
       "Solve",
       "Where the second camera is from the first.",
       phWorkflowState(setUp, hasSolution()),
       {},
       {}},
      {"apply",
       "Apply",
       "Puts the second camera there, from the camera the first's Lens "
       "Calibrator was applied to.",
       phWorkflowState(hasSolution(), false),
       "CameraComponent3d",
       {"PlaceCameraFromPairCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhCameraPairCalibratorResource>("CameraPairCalibratorResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhWorkflowResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Camera Pair Calibrator"))
      .property("structuredLight",
                &PhCameraPairCalibratorResource::getStructuredLight,
                &PhCameraPairCalibratorResource::setStructuredLight)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The scan both cameras watched: its camera is the first.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("secondCamera",
                &PhCameraPairCalibratorResource::getSecondCamera,
                &PhCameraPairCalibratorResource::setSecondCamera)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Which of the scan's Other Cameras is the second, from 1.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("firstLens", &PhCameraPairCalibratorResource::getFirstLens,
                &PhCameraPairCalibratorResource::setFirstLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description, "The first camera's solved lens.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("secondLens", &PhCameraPairCalibratorResource::getSecondLens,
                &PhCameraPairCalibratorResource::setSecondLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description, "The second camera's solved lens.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("baseline", &PhCameraPairCalibratorResource::getBaseline,
                &PhCameraPairCalibratorResource::setBaseline)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "Metres between the two cameras' lenses, measured. Nothing seen "
            "says how big things are.")
      .meta(PhMeta::WorkflowStep, "setup")
      .readonly_property("status", &PhCameraPairCalibratorResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("solution",
                         &PhCameraPairCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .method("solve", &PhCameraPairCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::Description,
            "Relates the two cameras from what both saw of the last scan.")
      .meta(PhMeta::WorkflowStep, "solve");
}
