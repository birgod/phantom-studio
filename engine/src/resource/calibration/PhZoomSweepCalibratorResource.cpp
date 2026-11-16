#include "resource/calibration/PhZoomSweepCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "core/PhFrameStamp.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"
#include "resource/calibration/PhLensResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>

namespace {
// Less than this between two readings is a ring at rest, not one being turned.
constexpr float kRestingRing = 0.002f;
} // namespace

struct PhZoomSweepCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhCalibrationBoardResource> board;
  PhRef<PhSensorSourceResource> encoder;
  std::string encoderSensor;
  PhRef<PhLensResource> lens;
  bool autoCapture = true;
  float stopSpacing = 0.05f;
  float restSeconds = 0.3f;
  int minCorners = 12;
  float baseNodalOffset = 0.0f;
  std::vector<PhZoomStopView> views;
  std::string solution;
  int stopsSolved = 0;
  int stopsLeftOut = 0;
  // The ring as last read, and since when it has been there.
  float restingZoom = -1.0f;
  float restingFocus = -1.0f;
  int64_t restingSinceNs = 0;
};

PhZoomSweepCalibratorResource::PhZoomSweepCalibratorResource()
    : _impl(std::make_shared<Impl>()) {}

PhZoomSweepCalibratorResource::~PhZoomSweepCalibratorResource() = default;

#define PH_LOCKED(...)                                                         \
  {                                                                            \
    std::lock_guard lock(_impl->mutex);                                        \
    __VA_ARGS__;                                                               \
  }

PhRef<PhCalibrationBoardResource>
PhZoomSweepCalibratorResource::getBoard() const {
  return _impl->board.shared();
}
void PhZoomSweepCalibratorResource::setBoard(
    PhRef<PhCalibrationBoardResource> board) {
  PH_LOCKED(_impl->board = board);
  notifyPropertyChanged("board");
}
PhRef<PhSensorSourceResource>
PhZoomSweepCalibratorResource::getEncoder() const {
  return _impl->encoder.shared();
}
void PhZoomSweepCalibratorResource::setEncoder(
    PhRef<PhSensorSourceResource> device) {
  PH_LOCKED(_impl->encoder = device);
  notifyPropertyChanged("encoder");
}
const std::string &PhZoomSweepCalibratorResource::getEncoderSensor() const {
  return _impl->encoderSensor;
}
void PhZoomSweepCalibratorResource::setEncoderSensor(const std::string &name) {
  PH_LOCKED(_impl->encoderSensor = name);
  notifyPropertyChanged("encoderSensor");
}
std::string PhZoomSweepCalibratorResource::getEncoderSensorListStr() const {
  auto *device = _impl->encoder.get();
  return device ? device->getSensorListStr(PhLensEncoderFrame::kKind)
                : std::string();
}
PhRef<PhLensResource> PhZoomSweepCalibratorResource::getLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lens;
}
void PhZoomSweepCalibratorResource::setLens(PhRef<PhLensResource> lens) {
  PH_LOCKED(_impl->lens = std::move(lens));
  notifyPropertyChanged("lens");
}
bool PhZoomSweepCalibratorResource::getAutoCapture() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->autoCapture;
}
void PhZoomSweepCalibratorResource::setAutoCapture(bool on) {
  PH_LOCKED(_impl->autoCapture = on);
  notifyPropertyChanged("autoCapture");
}
float PhZoomSweepCalibratorResource::getStopSpacing() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->stopSpacing;
}
void PhZoomSweepCalibratorResource::setStopSpacing(float spacing) {
  PH_LOCKED(_impl->stopSpacing = std::clamp(spacing, 0.001f, 1.0f));
  notifyPropertyChanged("stopSpacing");
}
float PhZoomSweepCalibratorResource::getRestSeconds() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->restSeconds;
}
void PhZoomSweepCalibratorResource::setRestSeconds(float seconds) {
  PH_LOCKED(_impl->restSeconds = std::max(seconds, 0.0f));
  notifyPropertyChanged("restSeconds");
}
int PhZoomSweepCalibratorResource::getMinCorners() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->minCorners;
}
void PhZoomSweepCalibratorResource::setMinCorners(int corners) {
  PH_LOCKED(_impl->minCorners = std::max(corners, 6));
  notifyPropertyChanged("minCorners");
}
float PhZoomSweepCalibratorResource::getBaseNodalOffset() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->baseNodalOffset;
}
void PhZoomSweepCalibratorResource::setBaseNodalOffset(float metres) {
  PH_LOCKED(_impl->baseNodalOffset = metres);
  notifyPropertyChanged("baseNodalOffset");
}
std::vector<PhZoomStopView> PhZoomSweepCalibratorResource::getViews() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->views;
}
void PhZoomSweepCalibratorResource::setViews(
    const std::vector<PhZoomStopView> &views) {
  PH_LOCKED(_impl->views = views);
  notifyPropertyChanged("views");
}
int PhZoomSweepCalibratorResource::getViewCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->views.size());
}
std::string PhZoomSweepCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solution;
}
int PhZoomSweepCalibratorResource::getStopsSolved() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->stopsSolved;
}
int PhZoomSweepCalibratorResource::getStopsLeftOut() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->stopsLeftOut;
}

std::vector<PhCalibrationBoard>
PhZoomSweepCalibratorResource::boardsToFind() const {
  std::lock_guard lock(_impl->mutex);
  auto *board = _impl->board.get();
  if (!board)
    return {};
  return {board->getBoard()};
}

void PhZoomSweepCalibratorResource::pictureSeen() {
  std::shared_ptr<PhLensEncoderSensor> sensor;
  float spacing, restSeconds;
  bool automatic;
  int fewest;
  {
    std::lock_guard lock(_impl->mutex);
    if (auto *device = _impl->encoder.get())
      sensor = device->find<PhLensEncoderSensor>(_impl->encoderSensor);
    automatic = _impl->autoCapture;
    spacing = _impl->stopSpacing;
    restSeconds = _impl->restSeconds;
    fewest = _impl->minCorners;
  }
  const auto rings = sensor ? sensor->latest() : nullptr;
  if (!rings || !automatic)
    return;
  const int64_t nowNs = PhFrameStamp::now();
  bool rested = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (std::abs(rings->zoom - _impl->restingZoom) > kRestingRing ||
        std::abs(rings->focus - _impl->restingFocus) > kRestingRing) {
      _impl->restingZoom = rings->zoom;
      _impl->restingFocus = rings->focus;
      _impl->restingSinceNs = nowNs;
    }
    rested = static_cast<double>(nowNs - _impl->restingSinceNs) * 1e-9 >=
             restSeconds;
    for (const PhZoomStopView &view : _impl->views)
      if (std::hypot(view.zoom - rings->zoom, view.focus - rings->focus) <
          spacing)
        rested = false;
  }
  if (!rested)
    return;
  const auto found = detections();
  if (!found.empty() && static_cast<int>(found.front().ids.size()) >= fewest)
    captureAt(rings->zoom, rings->focus);
}

bool PhZoomSweepCalibratorResource::capture() {
  std::shared_ptr<PhLensEncoderSensor> sensor;
  {
    std::lock_guard lock(_impl->mutex);
    if (auto *device = _impl->encoder.get())
      sensor = device->find<PhLensEncoderSensor>(_impl->encoderSensor);
  }
  const auto rings = sensor ? sensor->latest() : nullptr;
  if (!rings) {
    say(PhDiagnostic::warning(
        "The encoder has said nothing: captureAt() says where the rings are "
        "without one."));
    return false;
  }
  return captureAt(rings->zoom, rings->focus);
}

bool PhZoomSweepCalibratorResource::captureAt(float zoom, float focus) {
  const auto found = detections();
  int fewest;
  bool wholeBoard = false;
  {
    std::lock_guard lock(_impl->mutex);
    fewest = _impl->minCorners;
    if (auto *board = _impl->board.get())
      wholeBoard = !board->getBoard().isFoundInPart();
  }
  if (found.empty() || static_cast<int>(found.front().ids.size()) < fewest) {
    say(wholeBoard ? PhDiagnostic::error(
                         "This pattern has to be wholly in view, and zooming "
                         "in takes it out of the frame: a sweep wants ChArUco.")
                   : PhDiagnostic::warning(std::format(
                         "A stop needs {} corners of the board.", fewest)));
    return false;
  }
  size_t count;
  {
    std::lock_guard lock(_impl->mutex);
    // A stop taken again replaces the one that was there.
    std::erase_if(_impl->views, [&](const PhZoomStopView &view) {
      return view.zoom == zoom && view.focus == focus;
    });
    _impl->views.push_back({phBoardViewOf(found.front()), zoom, focus});
    count = _impl->views.size();
  }
  say(PhDiagnostic::info(
      std::format("{} stops, the last at zoom {:.3f}, focus {:.3f}. Turn on to "
                  "the next, and rest there.",
                  count, zoom, focus)));
  notifyPropertyChanged("views");
  return true;
}

void PhZoomSweepCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->solution.clear();
    _impl->stopsSolved = 0;
    _impl->stopsLeftOut = 0;
    _impl->restingZoom = -1.0f;
  }
  say(PhDiagnostic::info("Stops cleared."));
  notifyPropertyChanged("views");
}

bool PhZoomSweepCalibratorResource::solve() {
  auto *server = PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
  if (!server || !server->hasProvider()) {
    say(PhDiagnostic::error(
        "Nothing here can solve: enable the OpenCV plugin."));
    return false;
  }
  PhCalibrationBoard board;
  std::vector<PhZoomStopView> views;
  PhRef<PhLensResource> lens;
  float baseNodal;
  {
    std::lock_guard lock(_impl->mutex);
    auto *resource = _impl->board.get();
    if (!resource) {
      say(PhDiagnostic::info("Choose a calibration board."));
      return false;
    }
    board = resource->getBoard();
    views = _impl->views;
    lens = _impl->lens;
    baseNodal = _impl->baseNodalOffset;
  }
  if (!lens.get()) {
    say(PhDiagnostic::info("Choose a Lens asset for the answers to go into."));
    return false;
  }
  if (views.size() < 2) {
    say(PhDiagnostic::info("A sweep needs at least 2 stops."));
    return false;
  }
  auto calibrator = getLensCalibrator();
  if (!calibrator.get() || !calibrator->hasSolution()) {
    say(PhDiagnostic::info(
        "Solve the lens at one position with a Lens Calibrator, and choose it: "
        "that is what the other stops are measured from."));
    return false;
  }

  // The known stop, and the others outward from it: each starts from the one
  // before it, which is near.
  const float baseZoom = calibrator->getLensZoom();
  const float baseFocus = calibrator->getLensFocus();
  const auto distanceToBase = [&](const PhZoomStopView &view) {
    return std::hypot(view.zoom - baseZoom, view.focus - baseFocus);
  };
  std::sort(views.begin(), views.end(), [&](const auto &a, const auto &b) {
    return std::tie(a.focus, a.zoom) < std::tie(b.focus, b.zoom);
  });
  const auto nearest = std::min_element(
      views.begin(), views.end(), [&](const auto &a, const auto &b) {
        return distanceToBase(a) < distanceToBase(b);
      });
  float spacing;
  {
    std::lock_guard lock(_impl->mutex);
    spacing = _impl->stopSpacing;
  }
  if (distanceToBase(*nearest) > spacing) {
    say(PhDiagnostic::error(
        std::format("No stop at the rings the Lens Calibrator was solved at "
                    "(zoom {:.3f}, focus {:.3f}): take one there.",
                    baseZoom, baseFocus)));
    return false;
  }
  const auto viewOf = [&](const PhZoomStopView &stop) {
    PhCalibrationView seen;
    for (size_t i = 0; i < stop.board.ids.size(); ++i) {
      seen.objectPoints.push_back(board.pointPosition(stop.board.ids[i]));
      seen.imagePoints.emplace_back(stop.board.pixels[2 * i],
                                    stop.board.pixels[2 * i + 1]);
    }
    return seen;
  };
  const size_t base = static_cast<size_t>(nearest - views.begin());
  const PhCameraIntrinsics baseLens = calibrator->getIntrinsics().resized(
      views[base].board.width, views[base].board.height);
  const PhPoseSolution basePose =
      server->solvePose(baseLens, viewOf(views[base]));
  if (!basePose.solved) {
    say(PhDiagnostic::error(
        "Could not find the board at the known stop: " + basePose.error + "."));
    return false;
  }

  struct Answer {
    float zoom = 0.0f;
    float focus = 0.0f;
    PhCameraIntrinsics lens;
    float nodal = 0.0f;
  };
  std::vector<Answer> answers;
  answers.push_back({views[base].zoom, views[base].focus, baseLens, baseNodal});
  int leftOut = 0;
  int nodalHeld = 0;
  int bendHeld = 0;
  std::string firstProblem;
  double worst = 0.0;
  const auto walk = [&](int from, int to, int step) {
    PhCameraIntrinsics previous = baseLens;
    float previousShift = 0.0f;
    for (int i = from; i != to; i += step) {
      const PhZoomStopSolution stop =
          phSolveZoomStop(viewOf(views[i]), basePose.opticalFromObject,
                          previous, previousShift);
      if (!stop.solved) {
        ++leftOut;
        if (firstProblem.empty())
          firstProblem =
              std::format("zoom {:.3f}: {}", views[i].zoom, stop.error);
        continue;
      }
      nodalHeld += stop.nodalHeld;
      bendHeld += stop.bendHeld;
      worst = std::max(worst, stop.rms);
      previous = stop.intrinsics;
      previousShift = stop.nodalShift;
      answers.push_back({views[i].zoom, views[i].focus, stop.intrinsics,
                         baseNodal + stop.nodalShift});
    }
  };
  walk(static_cast<int>(base) + 1, static_cast<int>(views.size()), 1);
  walk(static_cast<int>(base) - 1, -1, -1);

  if (lens->getPointCount() > 0 &&
      lens->getTable().distortion() != PhLensDistortion::BrownConrady) {
    say(PhDiagnostic::error(
        "The Lens asset uses another distortion model: this needs "
        "Brown-Conrady."));
    return false;
  }
  for (const Answer &answer : answers) {
    PhCameraIntrinsics written = answer.lens;
    if (written.distortion == PhLensDistortion::None)
      written.distortion = PhLensDistortion::BrownConrady;
    if (!lens->addMeasurement(answer.zoom, answer.focus, written,
                              answer.nodal)) {
      say(PhDiagnostic::error("The Lens asset would not take the answers."));
      return false;
    }
  }
  std::string text =
      std::format("{} stops added to the lens, the worst {:.2f} px off.",
                  answers.size(), worst);
  if (nodalHeld)
    text += std::format(" {} kept the last stop's nodal point (the board looks "
                        "flat there).",
                        nodalHeld);
  if (bendHeld)
    text +=
        std::format(" {} kept the last stop's bending (the corners stay near "
                    "the middle there).",
                    bendHeld);
  if (leftOut)
    text += std::format(" {} left out; {}", leftOut, firstProblem);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->stopsSolved = static_cast<int>(answers.size());
    _impl->stopsLeftOut = leftOut;
    _impl->solution = text;
  }
  say(PhDiagnostic::error(text));
  notifyPropertyChanged("solution");
  return true;
}

void PhZoomSweepCalibratorResource::onEnable() {
  PhBoardCalibratorResource::onEnable();
}

void PhZoomSweepCalibratorResource::onDisable() {
  PhBoardCalibratorResource::onDisable();
}

std::vector<PhWorkflowStep> PhZoomSweepCalibratorResource::getSteps() const {
  const bool setUp = getCamera().get() && getBoard().get() &&
                     getEncoder().get() && getLens().get() &&
                     getLensCalibrator().get();
  const int stops = getViewCount();
  return {
      {"setup",
       "Camera, Board, Encoder and Lens",
       "The camera on a fixed tripod, a tilted board, the lens encoder, the "
       "Lens asset to fill and the Lens Calibrator solved at one ring "
       "position.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"capture",
       "Turn the Zoom",
       "Turn the ring slowly and stop now and then: a stop is taken every "
       "Stop Spacing.",
       phWorkflowState(setUp, stops >= 2),
       {},
       {}},
      {"solve",
       "Solve And Add To Lens",
       "Solves every stop against the one already known and adds them to "
       "the Lens asset.",
       phWorkflowState(stops >= 2, getStopsSolved() > 0),
       {},
       {}},
  };
}

PH_REGISTRATION {
  PhType<PhZoomStopView>("ZoomStopView")
      .module("Calibration")
      .constructor<>()
      .property("board", &PhZoomStopView::board)
      .property("zoom", &PhZoomStopView::zoom)
      .property("focus", &PhZoomStopView::focus);

  PhType<PhZoomSweepCalibratorResource>("ZoomSweepCalibratorResource")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhBoardCalibratorResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Zoom Sweep Calibrator"))
      .property("board", &PhZoomSweepCalibratorResource::getBoard,
                &PhZoomSweepCalibratorResource::setBoard)
      .meta(PhMeta::Description,
            "Tilted, and in view from the first stop to the last. It need not "
            "all be seen at the long end.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("encoder", &PhZoomSweepCalibratorResource::getEncoder,
                &PhZoomSweepCalibratorResource::setEncoder)
      .meta(PhMeta::Description, "What says where the rings are.")
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getEncoderSensorListStr",
              &PhZoomSweepCalibratorResource::getEncoderSensorListStr)
      .property(
          "encoderSensor",
          [](const PhZoomSweepCalibratorResource &c) {
            return c.getEncoderSensor();
          },
          [](PhZoomSweepCalibratorResource &c, const std::string &v) {
            c.setEncoderSensor(v);
          })
      .meta("options_method", "getEncoderSensorListStr")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("lens", &PhZoomSweepCalibratorResource::getLens,
                &PhZoomSweepCalibratorResource::setLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description, "The Lens asset the answers go into.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("autoCapture", &PhZoomSweepCalibratorResource::getAutoCapture,
                &PhZoomSweepCalibratorResource::setAutoCapture)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("stopSpacing", &PhZoomSweepCalibratorResource::getStopSpacing,
                &PhZoomSweepCalibratorResource::setStopSpacing)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How far along a ring from the last stop before the next.")
      .meta(PhMeta::WorkflowStep, "capture")
      .property("restSeconds", &PhZoomSweepCalibratorResource::getRestSeconds,
                &PhZoomSweepCalibratorResource::setRestSeconds)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("minCorners", &PhZoomSweepCalibratorResource::getMinCorners,
                &PhZoomSweepCalibratorResource::setMinCorners)
      .meta(PhMeta::Min, 6)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("baseNodalOffset",
                &PhZoomSweepCalibratorResource::getBaseNodalOffset,
                &PhZoomSweepCalibratorResource::setBaseNodalOffset)
      .meta(PhMeta::Description,
            "How far forward of the camera's node the picture is seen from at "
            "the known stop, in metres. The others are measured from it.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("views", &PhZoomSweepCalibratorResource::getViews,
                &PhZoomSweepCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("viewCount",
                         &PhZoomSweepCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "capture")
      .readonly_property("solution",
                         &PhZoomSweepCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .method("capture", &PhZoomSweepCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("captureAt", &PhZoomSweepCalibratorResource::captureAt)
      .params({"zoom", "focus"})
      .method("solve", &PhZoomSweepCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve And Add To Lens")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("clearViews", &PhZoomSweepCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Stops")
      .meta(PhMeta::WorkflowStep, "capture");
}
