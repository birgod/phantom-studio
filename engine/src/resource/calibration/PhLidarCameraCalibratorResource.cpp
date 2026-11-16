#include "resource/calibration/PhLidarCameraCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "core/PhPointCloud.hpp"
#include "device/range/PhRange.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"

#include <algorithm>
#include <format>
#include <mutex>

namespace {

constexpr size_t kFewestViews = 3;

} // namespace

struct PhLidarCameraCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhCalibrationBoardResource> board;
  PhRef<PhSensorSourceResource> scanner;
  std::string pointSensor;
  PhVector3f regionMin = PhVector3f(0.3f, -2.0f, -2.0f);
  PhVector3f regionMax = PhVector3f(6.0f, 2.0f, 2.0f);
  float tolerance = 0.02f;
  int minPoints = 40;
  int minCorners = 12;
  std::vector<PhLidarCameraView> views;
  bool solved = false;
  PhMatrix4f cameraFromScanner = PhMatrix4f::Identity();
  PhMatrix4f scannerToDevice = PhMatrix4f::Identity();
  double rms = 0.0;
};

PhLidarCameraCalibratorResource::PhLidarCameraCalibratorResource()
    : _impl(std::make_shared<Impl>()) {}

PhLidarCameraCalibratorResource::~PhLidarCameraCalibratorResource() = default;

PhRef<PhCalibrationBoardResource>
PhLidarCameraCalibratorResource::getBoard() const {
  return _impl->board.shared();
}
void PhLidarCameraCalibratorResource::setBoard(
    PhRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->board = board.shared();
  }
  notifyPropertyChanged("board");
}

PhRef<PhSensorSourceResource>
PhLidarCameraCalibratorResource::getScanner() const {
  return _impl->scanner.shared();
}
void PhLidarCameraCalibratorResource::setScanner(
    PhRef<PhSensorSourceResource> scanner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->scanner = scanner.shared();
  }
  notifyPropertyChanged("scanner");
}

const std::string &PhLidarCameraCalibratorResource::getPointSensor() const {
  return _impl->pointSensor;
}
void PhLidarCameraCalibratorResource::setPointSensor(const std::string &name) {
  _impl->pointSensor = name;
  notifyPropertyChanged("pointSensor");
}
std::string PhLidarCameraCalibratorResource::getPointSensorListStr() const {
  auto *device = _impl->scanner.get();
  return device ? device->getSensorListStr(PhPointCloudFrame::kKind)
                : std::string();
}

#define PH_LIDAR_SETTING(Type, Get, Set, member, property)                     \
  Type PhLidarCameraCalibratorResource::Get() const { return _impl->member; }  \
  void PhLidarCameraCalibratorResource::Set(const Type &value) {               \
    _impl->member = value;                                                     \
    notifyPropertyChanged(property);                                           \
  }
PH_LIDAR_SETTING(PhVector3f, getRegionMin, setRegionMin, regionMin, "regionMin")
PH_LIDAR_SETTING(PhVector3f, getRegionMax, setRegionMax, regionMax, "regionMax")
#undef PH_LIDAR_SETTING

float PhLidarCameraCalibratorResource::getTolerance() const {
  return _impl->tolerance;
}
void PhLidarCameraCalibratorResource::setTolerance(float metres) {
  _impl->tolerance = std::max(metres, 0.0001f);
  notifyPropertyChanged("tolerance");
}
int PhLidarCameraCalibratorResource::getMinPoints() const {
  return _impl->minPoints;
}
void PhLidarCameraCalibratorResource::setMinPoints(int points) {
  _impl->minPoints = std::max(points, 3);
  notifyPropertyChanged("minPoints");
}
int PhLidarCameraCalibratorResource::getMinCorners() const {
  return _impl->minCorners;
}
void PhLidarCameraCalibratorResource::setMinCorners(int corners) {
  _impl->minCorners = std::max(corners, 4);
  notifyPropertyChanged("minCorners");
}

std::vector<PhLidarCameraView>
PhLidarCameraCalibratorResource::getViews() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->views;
}
void PhLidarCameraCalibratorResource::setViews(
    const std::vector<PhLidarCameraView> &views) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views = views;
  }
  notifyPropertyChanged("views");
}
int PhLidarCameraCalibratorResource::getViewCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->views.size());
}

std::vector<PhCalibrationBoard>
PhLidarCameraCalibratorResource::boardsToFind() const {
  std::lock_guard lock(_impl->mutex);
  auto *board = _impl->board.get();
  return board ? std::vector<PhCalibrationBoard>{board->getBoard()}
               : std::vector<PhCalibrationBoard>{};
}

bool PhLidarCameraCalibratorResource::capture() {
  const std::vector<PhBoardDetection> found = detections();
  if (found.empty() ||
      static_cast<int>(found.front().ids.size()) < _impl->minCorners) {
    say(PhDiagnostic::warning(
        std::format("A view needs {} corners of the board in the camera.",
                    _impl->minCorners)));
    return false;
  }
  std::shared_ptr<PhPointCloudSensor> sensor;
  {
    std::lock_guard lock(_impl->mutex);
    if (auto *scanner = _impl->scanner.get())
      sensor = scanner->find<PhPointCloudSensor>(_impl->pointSensor);
  }
  const auto frame = sensor ? sensor->latest() : nullptr;
  if (!frame || !frame->points) {
    say(sensor ? PhDiagnostic::warning("The scanner has sent nothing yet.")
               : PhDiagnostic::info("Choose a scanner."));
    return false;
  }
  const PhVector3f low = _impl->regionMin;
  const PhVector3f high = _impl->regionMax;
  std::vector<PhVector3f> inRegion;
  const uint32_t pointCount = frame->points->getPointCount();
  for (uint32_t i = 0; i < pointCount; ++i) {
    PhVector3f p;
    if (!frame->points->readPosition(i, p))
      break;
    if (p.x() >= low.x() && p.x() <= high.x() && p.y() >= low.y() &&
        p.y() <= high.y() && p.z() >= low.z() && p.z() <= high.z())
      inRegion.push_back(p);
  }
  const PhPlaneFit fit = phFitPlane(inRegion, _impl->tolerance);
  if (!fit.found || static_cast<int>(fit.inliers) < _impl->minPoints) {
    say(PhDiagnostic::warning(
        std::format("{} points on a plane in the Region; a view needs {}.",
                    fit.found ? fit.inliers : 0, _impl->minPoints)));
    return false;
  }
  size_t count;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.push_back(
        {phBoardViewOf(found.front()), fit.plane.normal, fit.plane.distance});
    _impl->scannerToDevice = sensor->toDevice();
    count = _impl->views.size();
  }
  say(PhDiagnostic::info(std::format(
      "{} views ({} points on the board, {:.1f} mm off it). Tilt it "
      "up and down as well as side to side.",
      count, fit.inliers, fit.rms * 1000.0)));
  notifyPropertyChanged("views");
  return true;
}

void PhLidarCameraCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->solved = false;
  }
  say(PhDiagnostic::info("Views cleared."));
  notifyPropertyChanged("views");
}

bool PhLidarCameraCalibratorResource::solve() {
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider()) {
    say(PhDiagnostic::error(
        "Nothing here can solve: enable the OpenCV plugin."));
    return false;
  }
  PhCalibrationBoard board;
  std::vector<PhLidarCameraView> views;
  {
    std::lock_guard lock(_impl->mutex);
    auto *resource = _impl->board.get();
    if (!resource) {
      say(PhDiagnostic::info("Choose a calibration board."));
      return false;
    }
    board = resource->getBoard();
    views = _impl->views;
  }
  if (views.size() < kFewestViews) {
    say(PhDiagnostic::info(
        std::format("Solving needs at least {} views.", kFewestViews)));
    return false;
  }
  std::vector<PhPlane> inCamera, inScanner;
  for (const PhLidarCameraView &view : views) {
    const PhCameraIntrinsics lens =
        cameraLens(view.board.width, view.board.height);
    if (!lens.isValid()) {
      say(PhDiagnostic::info(
          "The camera's lens is not known: solve it with a Lens Calibrator."));
      return false;
    }
    PhCalibrationView seen;
    for (size_t i = 0; i < view.board.ids.size(); ++i) {
      seen.objectPoints.push_back(board.pointPosition(view.board.ids[i]));
      seen.imagePoints.emplace_back(view.board.pixels[2 * i],
                                    view.board.pixels[2 * i + 1]);
    }
    const PhPoseSolution pose = server->solvePose(lens, seen);
    if (!pose.solved)
      continue;
    inCamera.push_back(phBoardPlane(pose.opticalFromObject));
    inScanner.push_back({view.normal, view.distance});
  }
  const PhRigidSolution solution = phSolveFromPlanes(inCamera, inScanner);
  if (!solution.solved) {
    say(PhDiagnostic::error("Could not solve: " + solution.error + "."));
    return false;
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->solved = true;
    _impl->cameraFromScanner = solution.toFromFrom;
    _impl->rms = solution.rms;
  }
  say(PhDiagnostic::ok(std::format(
      "Solved from {} views: {:.1f} mm between what each says. A "
      "scanner with few lines wants 30 or more, whatever this says.",
      inCamera.size(), solution.rms * 1000.0)));
  notifyPropertyChanged("solution");
  return true;
}

bool PhLidarCameraCalibratorResource::hasSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solved;
}
PhMatrix4f PhLidarCameraCalibratorResource::getCameraFromScanner() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cameraFromScanner;
}
PhMatrix4f PhLidarCameraCalibratorResource::getCameraFromDevice() const {
  std::lock_guard lock(_impl->mutex);
  return PhMatrix4f(_impl->cameraFromScanner *
                    _impl->scannerToDevice.inverse());
}
double PhLidarCameraCalibratorResource::getRms() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rms;
}

std::string PhLidarCameraCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->solved)
    return {};
  const PhMatrix4f &m = _impl->cameraFromScanner;
  return std::format("the scanner from the camera: ({:.1f}, {:.1f}, {:.1f}) mm",
                     m(0, 3) * 1000.0f, m(1, 3) * 1000.0f, m(2, 3) * 1000.0f);
}

void PhLidarCameraCalibratorResource::onEnable() {
  PhBoardCalibratorResource::onEnable();
}

void PhLidarCameraCalibratorResource::onDisable() {
  PhBoardCalibratorResource::onDisable();
}

std::vector<PhWorkflowStep> PhLidarCameraCalibratorResource::getSteps() const {
  const bool setUp =
      getCamera().get() && getBoard().get() && getScanner().get();
  const auto views = static_cast<size_t>(getViewCount());
  return {
      {"setup",
       "Camera, Board and Scanner",
       "The camera, the board both will see and the scanner to place.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"capture",
       "Capture Views",
       std::format("Hold the board where both see it, turned three different "
                   "ways over the views: {} or more.",
                   kFewestViews),
       phWorkflowState(setUp, views >= kFewestViews),
       {},
       {}},
      {"solve",
       "Solve",
       "Where the scanner is from the camera.",
       phWorkflowState(views >= kFewestViews, hasSolution()),
       {},
       {}},
      {"apply",
       "Apply",
       "Puts a Sensor's node there, from the camera this camera's Lens "
       "Calibrator was applied to.",
       phWorkflowState(hasSolution(), false),
       "SensorComponent3d",
       {"PlaceScannerFromCalibratorCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhLidarCameraView>("LidarCameraView")
      .module("Calibration")
      .constructor<>()
      .property("board", &PhLidarCameraView::board)
      .property("normal", &PhLidarCameraView::normal)
      .property("distance", &PhLidarCameraView::distance);

  PhType<PhLidarCameraCalibratorResource>("LidarCameraCalibratorResource")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhBoardCalibratorResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("LiDAR Camera Calibrator"))
      .property("board", &PhLidarCameraCalibratorResource::getBoard,
                &PhLidarCameraCalibratorResource::setBoard)
      .meta(PhMeta::WorkflowStep, "setup")
      .property("scanner", &PhLidarCameraCalibratorResource::getScanner,
                &PhLidarCameraCalibratorResource::setScanner)
      .meta(PhMeta::Description, "The 3D scanner, or any device with points.")
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getPointSensorListStr",
              &PhLidarCameraCalibratorResource::getPointSensorListStr)
      .property(
          "pointSensor",
          [](const PhLidarCameraCalibratorResource &c) {
            return c.getPointSensor();
          },
          [](PhLidarCameraCalibratorResource &c, const std::string &v) {
            c.setPointSensor(v);
          })
      .meta("options_method", "getPointSensorListStr")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("regionMin", &PhLidarCameraCalibratorResource::getRegionMin,
                &PhLidarCameraCalibratorResource::setRegionMin)
      .meta(PhMeta::Description,
            "The box to look for the board in, in the scanner's frame: nothing "
            "flatter or bigger than the board may be in it.")
      .meta(PhMeta::WorkflowStep, "capture")
      .property("regionMax", &PhLidarCameraCalibratorResource::getRegionMax,
                &PhLidarCameraCalibratorResource::setRegionMax)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("tolerance", &PhLidarCameraCalibratorResource::getTolerance,
                &PhLidarCameraCalibratorResource::setTolerance)
      .meta(PhMeta::Description,
            "How far off the plane a point may be and still count, in metres: "
            "about the scanner's range noise.")
      .meta(PhMeta::WorkflowStep, "capture")
      .property("minPoints", &PhLidarCameraCalibratorResource::getMinPoints,
                &PhLidarCameraCalibratorResource::setMinPoints)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("minCorners", &PhLidarCameraCalibratorResource::getMinCorners,
                &PhLidarCameraCalibratorResource::setMinCorners)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("views", &PhLidarCameraCalibratorResource::getViews,
                &PhLidarCameraCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("viewCount",
                         &PhLidarCameraCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "capture")
      .readonly_property("solution",
                         &PhLidarCameraCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .method("capture", &PhLidarCameraCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description, "Counts what is in view now.")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("solve", &PhLidarCameraCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("clearViews", &PhLidarCameraCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views")
      .meta(PhMeta::WorkflowStep, "capture");
}
