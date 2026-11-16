#include "resource/calibration/PhHandEyeCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "device/sensor/PhSensors.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"

#include <algorithm>
#include <format>
#include <mutex>

namespace {

constexpr size_t kFewestViews = 3;

// A pose in the scene's axes as one in the optical convention poses are solved
// in, and back: the same mirror either way.
PhMatrix4f mirrored(const PhMatrix4f &pose) {
  const PhMatrix4f mirror = phSensorOpticalToScene();
  return PhMatrix4f(mirror * pose * mirror);
}

} // namespace

struct PhHandEyeCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhCalibrationBoardResource> board;
  PhRef<PhSensorSourceResource> tracker;
  std::string poseSensor;
  int minCorners = 12;
  std::vector<PhHandEyeView> views;
  bool solved = false;
  PhMatrix4f cameraInCarrier = PhMatrix4f::Identity();
  PhMatrix4f boardInBase = PhMatrix4f::Identity();
  double rms = 0.0;
};

PhHandEyeCalibratorResource::PhHandEyeCalibratorResource()
    : _impl(std::make_shared<Impl>()) {}

PhHandEyeCalibratorResource::~PhHandEyeCalibratorResource() = default;

PhRef<PhCalibrationBoardResource>
PhHandEyeCalibratorResource::getBoard() const {
  return _impl->board.shared();
}
void PhHandEyeCalibratorResource::setBoard(
    PhRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->board = board.shared();
  }
  notifyPropertyChanged("board");
}

PhRef<PhSensorSourceResource> PhHandEyeCalibratorResource::getTracker() const {
  return _impl->tracker.shared();
}
void PhHandEyeCalibratorResource::setTracker(
    PhRef<PhSensorSourceResource> tracker) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->tracker = tracker.shared();
  }
  notifyPropertyChanged("tracker");
}

const std::string &PhHandEyeCalibratorResource::getPoseSensor() const {
  return _impl->poseSensor;
}
void PhHandEyeCalibratorResource::setPoseSensor(const std::string &name) {
  _impl->poseSensor = name;
  notifyPropertyChanged("poseSensor");
}
std::string PhHandEyeCalibratorResource::getPoseSensorListStr() const {
  auto *device = _impl->tracker.get();
  return device ? device->getSensorListStr(PhPoseFrame::kKind) : std::string();
}

int PhHandEyeCalibratorResource::getMinCorners() const {
  return _impl->minCorners;
}
void PhHandEyeCalibratorResource::setMinCorners(int corners) {
  _impl->minCorners = std::max(corners, 4);
  notifyPropertyChanged("minCorners");
}

std::vector<PhHandEyeView> PhHandEyeCalibratorResource::getViews() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->views;
}
void PhHandEyeCalibratorResource::setViews(
    const std::vector<PhHandEyeView> &views) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views = views;
  }
  notifyPropertyChanged("views");
}
int PhHandEyeCalibratorResource::getViewCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->views.size());
}

std::vector<PhCalibrationBoard>
PhHandEyeCalibratorResource::boardsToFind() const {
  std::lock_guard lock(_impl->mutex);
  auto *board = _impl->board.get();
  return board ? std::vector<PhCalibrationBoard>{board->getBoard()}
               : std::vector<PhCalibrationBoard>{};
}

bool PhHandEyeCalibratorResource::capture() {
  std::shared_ptr<PhPoseSensor> sensor;
  {
    std::lock_guard lock(_impl->mutex);
    if (auto *tracker = _impl->tracker.get())
      sensor = tracker->find<PhPoseSensor>(_impl->poseSensor);
  }
  const auto frame = sensor ? sensor->latest() : nullptr;
  if (!frame) {
    say(sensor ? PhDiagnostic::warning("The tracker has said nothing yet.")
               : PhDiagnostic::info("Choose a tracker."));
    return false;
  }
  return captureAt(frame->position, frame->rotation);
}

bool PhHandEyeCalibratorResource::captureAt(const PhVector3f &position,
                                            const PhQuaternionf &rotation) {
  const std::vector<PhBoardDetection> found = detections();
  if (found.empty() ||
      static_cast<int>(found.front().ids.size()) < _impl->minCorners) {
    say(PhDiagnostic::warning(std::format(
        "A view needs {} corners of the board.", _impl->minCorners)));
    return false;
  }
  size_t count;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.push_back({phBoardViewOf(found.front()), position, rotation});
    count = _impl->views.size();
  }
  say(PhDiagnostic::info(
      std::format("{} views. Turn about different axes between each.", count)));
  notifyPropertyChanged("views");
  return true;
}

void PhHandEyeCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->solved = false;
  }
  say(PhDiagnostic::info("Views cleared."));
  notifyPropertyChanged("views");
}

bool PhHandEyeCalibratorResource::solve() {
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider()) {
    say(PhDiagnostic::error(
        "Nothing here can solve: enable the OpenCV plugin."));
    return false;
  }
  PhCalibrationBoard board;
  std::vector<PhHandEyeView> views;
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
  std::vector<PhMatrix4f> carrier, camera;
  std::vector<PhCalibrationView> seenViews;
  std::vector<PhCameraIntrinsics> lenses;
  for (const PhHandEyeView &view : views) {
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
    camera.push_back(pose.opticalFromObject);
    seenViews.push_back(std::move(seen));
    lenses.push_back(lens);
    carrier.push_back(
        mirrored(PhTransformf(view.position, view.rotation).toMatrix()));
  }
  const PhHandEyeSolution first = phSolveHandEye(carrier, camera);
  if (!first.solved) {
    say(PhDiagnostic::error("Could not solve: " + first.error + "."));
    return false;
  }
  const PhHandEyeRefinement refined =
      phRefineHandEye(first, carrier, seenViews, lenses);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->solved = true;
    _impl->cameraInCarrier = mirrored(refined.solution.toolFromOptical);
    // The board's frame is mirrored into a node's as an optical frame is.
    _impl->boardInBase = mirrored(refined.solution.baseFromObject);
    _impl->rms = refined.rms;
  }
  say(PhDiagnostic::ok(std::format(
      "Solved from {} views: the board's corners land within {:.2f} "
      "px of where they were seen.",
      carrier.size(), refined.rms)));
  notifyPropertyChanged("solution");
  return true;
}

bool PhHandEyeCalibratorResource::hasSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solved;
}
PhMatrix4f PhHandEyeCalibratorResource::getCameraInCarrier() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cameraInCarrier;
}
PhMatrix4f PhHandEyeCalibratorResource::getBoardInBase() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->boardInBase;
}
double PhHandEyeCalibratorResource::getRms() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rms;
}

std::string PhHandEyeCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->solved)
    return {};
  const PhMatrix4f &m = _impl->cameraInCarrier;
  return std::format("on the carrier: ({:.3f}, {:.3f}, {:.3f}) m\nleft over: "
                     "{:.2f} px",
                     m(0, 3), m(1, 3), m(2, 3), _impl->rms);
}

void PhHandEyeCalibratorResource::onEnable() {
  PhBoardCalibratorResource::onEnable();
}

void PhHandEyeCalibratorResource::onDisable() {
  PhBoardCalibratorResource::onDisable();
}

std::vector<PhWorkflowStep> PhHandEyeCalibratorResource::getSteps() const {
  const bool setUp =
      getCamera().get() && getBoard().get() && getTracker().get();
  const auto views = static_cast<size_t>(getViewCount());
  return {
      {"setup",
       "Camera, Board and Tracker",
       "The camera on its carrier, the board it will see and the tracker that "
       "says where the carrier is.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"capture",
       "Capture Views",
       std::format("Hold the carrier still with the board in view, and turn "
                   "it about two axes between views: {} or more.",
                   kFewestViews),
       phWorkflowState(setUp, views >= kFewestViews),
       {},
       {}},
      {"solve",
       "Solve",
       "Where the camera is on its carrier.",
       phWorkflowState(views >= kFewestViews, hasSolution()),
       {},
       {}},
      {"apply",
       "Apply",
       "Puts a camera's node there, under the node that follows the carrier.",
       phWorkflowState(hasSolution(), false),
       "CameraComponent3d",
       {"PlaceCameraOnCarrierCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhHandEyeView>("HandEyeView")
      .module("Calibration")
      .constructor<>()
      .property("board", &PhHandEyeView::board)
      .property("position", &PhHandEyeView::position)
      .property("rotation", &PhHandEyeView::rotation);

  PhType<PhHandEyeCalibratorResource>("HandEyeCalibratorResource")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhBoardCalibratorResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Hand-Eye Calibrator"))
      .property("board", &PhHandEyeCalibratorResource::getBoard,
                &PhHandEyeCalibratorResource::setBoard)
      .meta(PhMeta::Description, "The board, standing still throughout.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("tracker", &PhHandEyeCalibratorResource::getTracker,
                &PhHandEyeCalibratorResource::setTracker)
      .meta(PhMeta::Description,
            "The device that says where the carrier is: a tracked head. A "
            "script or a robot can hand poses in instead (captureAt).")
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getPoseSensorListStr",
              &PhHandEyeCalibratorResource::getPoseSensorListStr)
      .property(
          "poseSensor",
          [](const PhHandEyeCalibratorResource &c) {
            return c.getPoseSensor();
          },
          [](PhHandEyeCalibratorResource &c, const std::string &v) {
            c.setPoseSensor(v);
          })
      .meta("options_method", "getPoseSensorListStr")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("minCorners", &PhHandEyeCalibratorResource::getMinCorners,
                &PhHandEyeCalibratorResource::setMinCorners)
      .meta(PhMeta::Min, 4)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("views", &PhHandEyeCalibratorResource::getViews,
                &PhHandEyeCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("viewCount",
                         &PhHandEyeCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "capture")
      .readonly_property("solution", &PhHandEyeCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .method("capture", &PhHandEyeCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description, "Counts what is in view now.")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("captureAt", &PhHandEyeCalibratorResource::captureAt)
      .params({"position", "rotation"})
      .method("solve", &PhHandEyeCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("clearViews", &PhHandEyeCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views")
      .meta(PhMeta::WorkflowStep, "capture");
}
