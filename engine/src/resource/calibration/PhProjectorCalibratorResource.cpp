#include "resource/calibration/PhProjectorCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "calibration/PhTwoView.hpp"
#include "core/PhImage.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "resource/calibration/PhStructuredLightResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <thread>

namespace {

constexpr size_t kFewestViews = 4;
// Far more than a solver needs from a view, and each is saved with the project.
constexpr size_t kMostScannedPoints = 1500;

PhCalibrationServer *calibrationServer() {
  return PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
}

} // namespace

struct PhProjectorCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhRef<PhCalibrationBoardResource> printed;
  PhRef<PhCalibrationBoardResource> projected;
  PhRef<PhStructuredLightResource> scanner;
  int minCorners = 12;
  std::atomic<bool> scanInProgress{false};
  std::vector<PhProjectorView> views;
  PhCameraIntrinsics intrinsics;
  PhMatrix4f opticalFromCamera = PhMatrix4f::Identity();
  double rms = 0.0;
  float baseline = 0.0f;
  float throwRatio = 0.0f;
  PhVector2f lensShift = PhVector2f::Zero();
  bool solveShift = true;
  bool solveDistortion = true;
  // Each view's error as last solved, in pixels; negative for one not used.
  std::vector<double> viewErrors;
};

PhProjectorCalibratorResource::PhProjectorCalibratorResource()
    : _impl(std::make_shared<Impl>()) {}

PhProjectorCalibratorResource::~PhProjectorCalibratorResource() {
  // A scan it started comes back to it when it finishes.
  auto *scanner = _impl->scanner.get();
  if (scanner && _impl->scanInProgress) {
    scanner->cancelScan();
    while (_impl->scanInProgress)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

PhRef<PhStructuredLightResource>
PhProjectorCalibratorResource::getStructuredLight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scanner;
}
void PhProjectorCalibratorResource::setStructuredLight(
    PhRef<PhStructuredLightResource> scanner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->scanner = std::move(scanner);
  }
  notifyPropertyChanged("structuredLight");
}

PhRef<PhCalibrationBoardResource>
PhProjectorCalibratorResource::getPrintedBoard() const {
  return _impl->printed.shared();
}
void PhProjectorCalibratorResource::setPrintedBoard(
    PhRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->printed = board.shared();
  }
  notifyPropertyChanged("printedBoard");
}

PhRef<PhCalibrationBoardResource>
PhProjectorCalibratorResource::getProjectedBoard() const {
  return _impl->projected.shared();
}
void PhProjectorCalibratorResource::setProjectedBoard(
    PhRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->projected = board.shared();
  }
  notifyPropertyChanged("projectedBoard");
}

int PhProjectorCalibratorResource::getMinCorners() const {
  return _impl->minCorners;
}
void PhProjectorCalibratorResource::setMinCorners(int corners) {
  _impl->minCorners = std::max(corners, 4);
  notifyPropertyChanged("minCorners");
}

std::vector<PhProjectorView> PhProjectorCalibratorResource::getViews() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->views;
}
void PhProjectorCalibratorResource::setViews(
    const std::vector<PhProjectorView> &views) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views = views;
  }
  notifyPropertyChanged("views");
}
int PhProjectorCalibratorResource::getViewCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->views.size());
}

std::vector<PhCalibrationBoard>
PhProjectorCalibratorResource::boardsToFind() const {
  std::lock_guard lock(_impl->mutex);
  auto *printed = _impl->printed.get();
  auto *projected = _impl->projected.get();
  if (!printed)
    return {};
  if (!projected)
    return {printed->getBoard()};
  return {printed->getBoard(), projected->getBoard()};
}

bool PhProjectorCalibratorResource::capture() {
  // Neither fails by itself: one reads the printed board as the thrown one
  // and the answer is simply wrong, the other has no pixels to solve from.
  {
    std::lock_guard lock(_impl->mutex);
    auto *printed = _impl->printed.get();
    auto *projected = _impl->projected.get();
    if (printed && projected &&
        phBoardsConfusable(printed->getBoard(), projected->getBoard())) {
      say(PhDiagnostic::error(
          "Each of the two boards would be read as the other. Give the "
          "projected board another dictionary, or another pattern."));
      return false;
    }
    if (projected &&
        projected->getSizing() != PhCalibrationBoardSizing::Screen) {
      say(PhDiagnostic::error(
          "The projected board has to be sized for a Screen, so its pixels are "
          "known."));
      return false;
    }
  }
  const std::vector<PhBoardDetection> found = detections();
  if (found.size() < 2) {
    say(PhDiagnostic::info("Choose both boards, and show them to the camera."));
    return false;
  }
  const auto corners = [](const PhBoardDetection &d) {
    return static_cast<int>(d.ids.size());
  };
  const int least = _impl->minCorners;
  if (corners(found[0]) < least || corners(found[1]) < least) {
    say(PhDiagnostic::warning(
        std::format("{} printed and {} projected corners in view; a view needs "
                    "{} of each.",
                    corners(found[0]), corners(found[1]), least)));
    return false;
  }
  size_t count;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.push_back({phBoardViewOf(found[0]), phBoardViewOf(found[1])});
    count = _impl->views.size();
  }
  say(PhDiagnostic::info(
      count < kFewestViews
          ? std::format("{} views. Move and tilt the surface between each.",
                        count)
          : std::format("{} views. Solve when there are enough angles.",
                        count)));
  notifyPropertyChanged("views");
  return true;
}

bool PhProjectorCalibratorResource::scanView() {
  auto *server = calibrationServer();
  PhRef<PhStructuredLightResource> scanner;
  bool hasPrinted;
  {
    std::lock_guard lock(_impl->mutex);
    scanner = _impl->scanner;
    hasPrinted = _impl->printed.get() != nullptr;
  }
  if (!server || !server->hasProvider()) {
    say(PhDiagnostic::error(
        "Nothing here can find a board: enable the OpenCV plugin."));
    return false;
  }
  if (!scanner.get() || !hasPrinted) {
    say(PhDiagnostic::info(
        "Choose a printed board and a Structured Light asset."));
    return false;
  }
  say(PhDiagnostic::info("Scanning: hold the surface still."));
  _impl->scanInProgress = true;
  auto *scanning = scanner.get();
  const bool started = scanning->scan([this, scanning](bool worked) {
    if (worked) {
      PhCalibrationBoard printed;
      int least;
      {
        std::lock_guard lock(_impl->mutex);
        if (auto *board = _impl->printed.get())
          printed = board->getBoard();
        least = _impl->minCorners;
      }
      const auto white = scanning->getWhiteFrame();
      auto *server = calibrationServer();
      PhBoardDetection found;
      if (white && server) {
        found = server->detectBoard(*white, printed);
        found.width = white->width();
        found.height = white->height();
      }
      if (static_cast<int>(found.ids.size()) < least) {
        say(PhDiagnostic::warning(
            std::format("Scanned, but {} corners of the printed board could be "
                        "found; a view needs {}.",
                        found.ids.size(), least)));
      } else {
        float left = found.pixels[0].x(), right = left;
        float top = found.pixels[0].y(), bottom = top;
        for (const PhVector2f &pixel : found.pixels) {
          left = std::min(left, pixel.x());
          right = std::max(right, pixel.x());
          top = std::min(top, pixel.y());
          bottom = std::max(bottom, pixel.y());
        }
        const float marginX = 0.1f * (right - left);
        const float marginY = 0.1f * (bottom - top);
        const PhProjectionSamples samples = scanning->getSamples();
        std::vector<float> points;
        for (int row = 0; row < samples.rows(); ++row)
          for (int column = 0; column < samples.columns(); ++column) {
            const float x = static_cast<float>(column * samples.spacing);
            const float y = static_cast<float>(row * samples.spacing);
            const float *value =
                samples.values.data() +
                (static_cast<size_t>(row) * samples.columns() + column) * 2;
            if (value[0] >= 0.0f && x >= left - marginX &&
                x <= right + marginX && y >= top - marginY &&
                y <= bottom + marginY)
              points.insert(points.end(), {x, y, value[0], value[1]});
          }
        const size_t count = points.size() / 4;
        if (count > kMostScannedPoints) {
          std::vector<float> fewer;
          fewer.reserve(kMostScannedPoints * 4);
          for (size_t i = 0; i < kMostScannedPoints; ++i) {
            const size_t from = i * count / kMostScannedPoints;
            fewer.insert(fewer.end(), points.begin() + from * 4,
                         points.begin() + (from + 1) * 4);
          }
          points = std::move(fewer);
        }
        size_t views;
        {
          std::lock_guard lock(_impl->mutex);
          PhProjectorView view;
          view.printed = phBoardViewOf(found);
          view.scanned = std::move(points);
          view.scanWidth = samples.projectorWidth;
          view.scanHeight = samples.projectorHeight;
          _impl->views.push_back(std::move(view));
          views = _impl->views.size();
        }
        say(PhDiagnostic::info(
            std::format("{} views, the last of {} points. Move and tilt the "
                        "surface between each.",
                        views, count)));
        notifyPropertyChanged("views");
      }
    } else {
      say(PhDiagnostic::error("The scan did not work: " +
                              scanning->getStatus().message));
    }
    _impl->scanInProgress = false;
  });
  if (!started) {
    _impl->scanInProgress = false;
    say(PhDiagnostic::warning("A scan is already running."));
    return false;
  }
  return true;
}

void PhProjectorCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->viewErrors.clear();
    _impl->intrinsics = {};
  }
  say(PhDiagnostic::info("Views cleared."));
  notifyPropertyChanged("views");
}

void PhProjectorCalibratorResource::removeWorstView() {
  size_t worst = 0;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->viewErrors.size() != _impl->views.size() ||
        _impl->views.empty()) {
      worst = 0;
    } else {
      worst = static_cast<size_t>(std::ranges::max_element(_impl->viewErrors) -
                                  _impl->viewErrors.begin()) +
              1;
      _impl->views.erase(_impl->views.begin() +
                         static_cast<std::ptrdiff_t>(worst - 1));
      _impl->viewErrors.clear();
    }
  }
  if (!worst) {
    say(PhDiagnostic::info("Solve first: that says which view fits worst."));
    return;
  }
  notifyPropertyChanged("views");
  if (solve())
    say(PhDiagnostic::ok(
        std::format("Dropped view {}. {}", worst, getSolution())));
}

std::vector<double> PhProjectorCalibratorResource::getViewErrors() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->viewErrors;
}

bool PhProjectorCalibratorResource::solve() {
  auto *server = calibrationServer();
  if (!server || !server->hasProvider()) {
    say(PhDiagnostic::error(
        "Nothing here can solve: enable the OpenCV plugin."));
    return false;
  }
  PhCalibrationBoardResource *printedResource;
  PhCalibrationBoardResource *projectedResource;
  std::vector<PhProjectorView> views;
  {
    std::lock_guard lock(_impl->mutex);
    printedResource = _impl->printed.get();
    projectedResource = _impl->projected.get();
    views = _impl->views;
  }
  if (!printedResource) {
    say(PhDiagnostic::info("Choose the printed board."));
    return false;
  }
  if (views.size() < kFewestViews) {
    say(PhDiagnostic::info(
        std::format("Solving needs at least {} views.", kFewestViews)));
    return false;
  }
  const PhCalibrationBoard printed = printedResource->getBoard();
  // How many pixels the projector has: said by the scans, or by the board it
  // was shown.
  int width = 0;
  int height = 0;
  bool anyBoards = false;
  for (const PhProjectorView &view : views) {
    if (view.scanned.empty()) {
      anyBoards = true;
      continue;
    }
    if (width != 0 && (width != view.scanWidth || height != view.scanHeight)) {
      say(PhDiagnostic::error("These views were scanned at different sizes."));
      return false;
    }
    width = view.scanWidth;
    height = view.scanHeight;
  }
  if (anyBoards) {
    if (!projectedResource) {
      say(PhDiagnostic::info("Choose the projected board."));
      return false;
    }
    if (projectedResource->getSizing() != PhCalibrationBoardSizing::Screen) {
      say(PhDiagnostic::error(
          "The projected board has to be sized to the projector's screen."));
      return false;
    }
    if (width != 0 && (width != projectedResource->getScreenWidth() ||
                       height != projectedResource->getScreenHeight())) {
      say(PhDiagnostic::error(
          "The scans and the projected board are of different sizes."));
      return false;
    }
    width = projectedResource->getScreenWidth();
    height = projectedResource->getScreenHeight();
  }

  // Each view: where the surface is, from the printed board, and then where on
  // it each thrown corner fell.
  std::vector<PhCalibrationView> thrown;
  std::vector<PhMatrix4f> opticalFromSurface;
  std::vector<size_t> used; // which of `views` each of `thrown` is
  for (size_t index = 0; index < views.size(); ++index) {
    const PhProjectorView &view = views[index];
    const PhCameraIntrinsics camera =
        cameraLens(view.printed.width, view.printed.height);
    if (!camera.isValid()) {
      say(PhDiagnostic::info(
          "The camera's lens is not known: solve it with a Lens Calibrator."));
      return false;
    }
    PhCalibrationView seen;
    for (size_t i = 0; i < view.printed.ids.size(); ++i) {
      seen.objectPoints.push_back(printed.pointPosition(view.printed.ids[i]));
      seen.imagePoints.emplace_back(view.printed.pixels[2 * i],
                                    view.printed.pixels[2 * i + 1]);
    }
    const PhPoseSolution pose = server->solvePose(camera, seen);
    if (!pose.solved)
      continue;
    PhCalibrationView onSurface;
    // What a scan found on the board: off it, a camera pixel may be on
    // anything, and only the board says where a surface is.
    for (size_t i = 0; i + 3 < view.scanned.size(); i += 4) {
      PhVector3f place;
      if (phPixelOnPlane(camera, pose.opticalFromObject, view.scanned[i],
                         view.scanned[i + 1], place) &&
          std::abs(place.x()) <= 0.5f * printed.width() &&
          std::abs(place.y()) <= 0.5f * printed.height()) {
        onSurface.objectPoints.push_back(place);
        onSurface.imagePoints.emplace_back(view.scanned[i + 2],
                                           view.scanned[i + 3]);
      }
    }
    for (size_t i = 0; projectedResource && i < view.projected.ids.size();
         ++i) {
      PhVector2f source;
      PhVector3f place;
      if (projectedResource->screenPixelOfPoint(view.projected.ids[i],
                                                source) &&
          phPixelOnPlane(camera, pose.opticalFromObject,
                         view.projected.pixels[2 * i],
                         view.projected.pixels[2 * i + 1], place)) {
        onSurface.objectPoints.push_back(place);
        onSurface.imagePoints.push_back(source);
      }
    }
    if (onSurface.objectPoints.size() >= 6) {
      thrown.push_back(std::move(onSurface));
      opticalFromSurface.push_back(pose.opticalFromObject);
      used.push_back(index);
    }
  }
  if (thrown.size() < kFewestViews) {
    say(PhDiagnostic::error(
        "Too few views could be used: is the camera's lens the right one?"));
    return false;
  }

  PhIntrinsicsOptions options;
  options.noDistortion = !getSolveDistortion();
  // Radial only. A tangential term moves the picture as a shifted centre
  // does, and a projector's centre is far off its middle (its lens shift):
  // solved together, the shift came out 60 pixels wrong from eight views.
  options.zeroTangent = true;
  const PhIntrinsicsSolution lens =
      server->solveIntrinsics(thrown, width, height, options);
  if (!lens.solved) {
    say(PhDiagnostic::error("Could not solve: " + lens.error));
    return false;
  }
  std::vector<PhMatrix4f> relations;
  for (size_t v = 0; v < thrown.size(); ++v) {
    const PhPoseSolution pose = server->solvePose(lens.intrinsics, thrown[v]);
    if (pose.solved)
      relations.emplace_back(pose.opticalFromObject.toEigen() *
                             opticalFromSurface[v].inverse().toEigen());
  }
  if (relations.empty()) {
    say(PhDiagnostic::error("Could not place the projector."));
    return false;
  }
  std::vector<double> errors(views.size(), -1.0);
  for (size_t v = 0; v < used.size() && v < lens.viewRms.size(); ++v)
    errors[used[v]] = lens.viewRms[v];
  {
    std::lock_guard lock(_impl->mutex);
    _impl->intrinsics = lens.intrinsics;
    _impl->opticalFromCamera = phAveragePose(relations);
    _impl->rms = lens.rms;
    _impl->viewErrors = std::move(errors);
  }
  say(PhDiagnostic::ok(std::format("Solved: {:.3f} px from {} views.", lens.rms,
                                   thrown.size())));
  notifyPropertyChanged("solution");
  return true;
}

bool PhProjectorCalibratorResource::getSolveDistortion() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solveDistortion;
}

void PhProjectorCalibratorResource::setSolveDistortion(bool solve) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->solveDistortion == solve)
      return;
    _impl->solveDistortion = solve;
  }
  notifyPropertyChanged("solveDistortion");
}

float PhProjectorCalibratorResource::getBaseline() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->baseline;
}
void PhProjectorCalibratorResource::setBaseline(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->baseline = std::max(metres, 0.0f);
  }
  notifyPropertyChanged("baseline");
}
float PhProjectorCalibratorResource::getThrowRatio() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->throwRatio;
}
void PhProjectorCalibratorResource::setThrowRatio(float ratio) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->throwRatio = std::max(ratio, 0.0f);
  }
  notifyPropertyChanged("throwRatio");
}
PhVector2f PhProjectorCalibratorResource::getLensShift() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensShift;
}
void PhProjectorCalibratorResource::setLensShift(const PhVector2f &shift) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lensShift = shift;
  }
  notifyPropertyChanged("lensShift");
}
bool PhProjectorCalibratorResource::getSolveShift() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solveShift;
}
void PhProjectorCalibratorResource::setSolveShift(bool solve) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->solveShift = solve;
  }
  notifyPropertyChanged("solveShift");
}

bool PhProjectorCalibratorResource::solveFromScan() {
  PhRef<PhStructuredLightResource> scanner;
  float baseline;
  float throwRatio;
  PhVector2f shift;
  bool solveShift;
  {
    std::lock_guard lock(_impl->mutex);
    scanner = _impl->scanner;
    baseline = _impl->baseline;
    throwRatio = _impl->throwRatio;
    shift = _impl->lensShift;
    solveShift = _impl->solveShift;
  }
  if (!scanner.get()) {
    say(PhDiagnostic::info(
        "Choose a Structured Light asset, and scan something with depth: a "
        "corner, a set."));
    return false;
  }
  if (!(baseline > 0.0f)) {
    say(PhDiagnostic::info(
        "Measure the distance between the camera's lens and the projector's "
        "and give it as the Baseline: nothing seen says how big things are."));
    return false;
  }
  const PhProjectionSamples samples = scanner->getSamples();
  if (!samples.isValid()) {
    say(PhDiagnostic::error(
        "The Structured Light asset has no scan: scan first."));
    return false;
  }
  const PhCameraIntrinsics camera = cameraLens(samples.width, samples.height);
  if (!camera.isValid()) {
    say(PhDiagnostic::info(
        "The camera's lens is not known: solve it with a Lens Calibrator."));
    return false;
  }

  std::vector<PhVector2f> seen;
  std::vector<PhVector2f> thrown;
  for (int row = 0; row < samples.rows(); ++row)
    for (int column = 0; column < samples.columns(); ++column) {
      const float *value =
          samples.values.data() +
          (static_cast<size_t>(row) * samples.columns() + column) * 2;
      if (value[0] < 0.0f)
        continue;
      seen.emplace_back(static_cast<float>(column * samples.spacing),
                        static_cast<float>(row * samples.spacing));
      thrown.emplace_back(value[0], value[1]);
    }

  PhTwoViewOptions options;
  options.first = camera;
  PhCameraIntrinsics &projector = options.second;
  projector.width = samples.projectorWidth;
  projector.height = samples.projectorHeight;
  projector.fx = projector.fy =
      throwRatio * static_cast<float>(samples.projectorWidth);
  projector.cx =
      0.5f * (1.0f - shift.x()) * static_cast<float>(projector.width) - 0.5f;
  projector.cy =
      0.5f * (1.0f + shift.y()) * static_cast<float>(projector.height) - 0.5f;
  options.solveFocal = !(throwRatio > 0.0f);
  options.solveCentreY = solveShift;
  options.baseline = baseline;
  const PhTwoViewSolution solution = phSolveTwoViews(seen, thrown, options);
  if (!solution.solved) {
    say(PhDiagnostic::error("Could not solve: " + solution.error + "."));
    return false;
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->intrinsics = solution.second;
    _impl->opticalFromCamera = solution.secondFromFirst;
    _impl->rms = solution.rms;
  }
  const PhCameraIntrinsics &k = solution.second;
  say(PhDiagnostic::ok(std::format(
      "Solved from {} of {} places, {:.3f} px: throw ratio {:.3f}{}, lens "
      "shift {:.3f}{}.",
      solution.inliers, solution.pairs, solution.rms, k.fx / k.width,
      options.solveFocal
          ? std::format(" (±{:.2f}%)", 100.0 * solution.focalUncertainty)
          : std::string(" (given)"),
      2.0f * (k.cy + 0.5f) / k.height - 1.0f,
      options.solveCentreY
          ? std::format(" (±{:.1f} px)", solution.centreUncertainty)
          : std::string(" (given)"))));
  notifyPropertyChanged("solution");
  return true;
}

bool PhProjectorCalibratorResource::hasSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->intrinsics.isValid();
}
PhCameraIntrinsics PhProjectorCalibratorResource::getIntrinsics() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->intrinsics;
}
PhMatrix4f PhProjectorCalibratorResource::getOpticalFromCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->opticalFromCamera;
}
PhCameraIntrinsics
PhProjectorCalibratorResource::getCameraIntrinsics(int width,
                                                   int height) const {
  return cameraLens(width, height);
}
double PhProjectorCalibratorResource::getRms() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rms;
}

std::string PhProjectorCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->intrinsics.isValid())
    return {};
  const PhCameraIntrinsics &k = _impl->intrinsics;
  const PhMatrix4f inCamera(_impl->opticalFromCamera.inverse());
  return std::format(
      "fx {:.1f}  fy {:.1f}\ncx {:.1f}  cy {:.1f}\nfrom the camera: "
      "({:.3f}, {:.3f}, {:.3f}) m",
      k.fx, k.fy, k.cx, k.cy, inCamera(0, 3), inCamera(1, 3), inCamera(2, 3));
}

std::vector<PhWorkflowStep> PhProjectorCalibratorResource::getSteps() const {
  const bool setUp = getCamera().get() && getPrintedBoard().get() &&
                     (getProjectedBoard().get() || getStructuredLight().get());
  const auto views = static_cast<size_t>(getViewCount());
  return {
      {"setup",
       "Camera and Boards",
       "The camera, the printed board on the surface, and what the projector "
       "shows: a projected board, or a Structured Light scan.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"capture",
       "Capture Views",
       std::format("Move the surface between views, the printed board and the "
                   "projection both in sight: {} or more. Solve From Scan "
                   "needs none.",
                   kFewestViews),
       phWorkflowState(setUp, views >= kFewestViews),
       {},
       {}},
      {"solve",
       "Solve",
       "The projector's lens and where it is from the camera. From the views, "
       "or from one scan of something with depth (Solve From Scan).",
       phWorkflowState(setUp, hasSolution()),
       {},
       {}},
      {"apply",
       "Apply",
       "Gives a projector the lens and puts it where it is, from the camera "
       "the camera's Lens Calibrator was applied to.",
       phWorkflowState(hasSolution(), false),
       "ProjectorComponent3d",
       {"ApplyProjectorCalibrationCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhProjectorView>("ProjectorView")
      .module("Calibration")
      .constructor<>()
      .property("printed", &PhProjectorView::printed)
      .property("projected", &PhProjectorView::projected)
      .property("scanned", &PhProjectorView::scanned)
      .property("scanWidth", &PhProjectorView::scanWidth)
      .property("scanHeight", &PhProjectorView::scanHeight);

  PhType<PhProjectorCalibratorResource>("ProjectorCalibratorResource")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhBoardCalibratorResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Projector Calibrator"))
      .property("printedBoard", &PhProjectorCalibratorResource::getPrintedBoard,
                &PhProjectorCalibratorResource::setPrintedBoard)
      .meta(PhMeta::Description,
            "The board printed and fixed flat on the surface, which says where "
            "the surface is.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("projectedBoard",
                &PhProjectorCalibratorResource::getProjectedBoard,
                &PhProjectorCalibratorResource::setProjectedBoard)
      .meta(PhMeta::Description,
            "The board the projector shows, sized to its screen, with another "
            "dictionary than the printed one. Show it through the projector's "
            "output on a Sprite.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("structuredLight",
                &PhProjectorCalibratorResource::getStructuredLight,
                &PhProjectorCalibratorResource::setStructuredLight)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Scans what the projector puts on the printed board, instead of "
            "showing a projected board: thousands of points in place of some "
            "dozens, and the surface has to hold still through each.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("minCorners", &PhProjectorCalibratorResource::getMinCorners,
                &PhProjectorCalibratorResource::setMinCorners)
      .meta(PhMeta::Min, 4)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("views", &PhProjectorCalibratorResource::getViews,
                &PhProjectorCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .property("solveDistortion",
                &PhProjectorCalibratorResource::getSolveDistortion,
                &PhProjectorCalibratorResource::setSolveDistortion)
      .meta(PhMeta::Description,
            "Works out how the projector's lens bends too (radially: k1 and "
            "k2), which its light and the picture rendered for it then draw. "
            "Off, a straight lens.")
      .meta(PhMeta::WorkflowStep, "solve")
      .readonly_property("viewCount",
                         &PhProjectorCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "capture")
      .readonly_property("solution",
                         &PhProjectorCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .method("capture", &PhProjectorCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description, "Counts what is in view now.")
      .meta(PhMeta::WorkflowStep, "capture")
      .readonly_property("viewErrors",
                         &PhProjectorCalibratorResource::getViewErrors)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Each view's error as last solved, in pixels: the one far above "
            "the rest is the one to drop (-1: not used).")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("removeWorstView",
              &PhProjectorCalibratorResource::removeWorstView)
      .meta(PhMeta::AssetAction, "Remove Worst View")
      .meta(PhMeta::Description,
            "Drops the view the last solution fitted worst, and solves again.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("scanView", &PhProjectorCalibratorResource::scanView)
      .meta(PhMeta::AssetAction, "Scan View")
      .meta(PhMeta::Description,
            "Scans the surface through the Structured Light asset, and counts "
            "what it finds on the printed board. Hold it still until it says.")
      .meta(PhMeta::WorkflowStep, "capture")
      .property("baseline", &PhProjectorCalibratorResource::getBaseline,
                &PhProjectorCalibratorResource::setBaseline)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "For Solve From Scan: metres between the camera's lens and the "
            "projector's, measured. Nothing seen says how big things are.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("throwRatio", &PhProjectorCalibratorResource::getThrowRatio,
                &PhProjectorCalibratorResource::setThrowRatio)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Description,
            "For Solve From Scan: the projector's throw distance over its "
            "picture's width, from its specification. 0 solves it.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("lensShift", &PhProjectorCalibratorResource::getLensShift,
                &PhProjectorCalibratorResource::setLensShift)
      .meta(PhMeta::Description,
            "For Solve From Scan: the projector's lens shift, as a share of "
            "half its picture. Across is taken as given; up and down too, "
            "unless Solve Shift.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("solveShift", &PhProjectorCalibratorResource::getSolveShift,
                &PhProjectorCalibratorResource::setSolveShift)
      .meta(PhMeta::Description,
            "For Solve From Scan: works out the lens shift up and down.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("solve", &PhProjectorCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("solveFromScan", &PhProjectorCalibratorResource::solveFromScan)
      .meta(PhMeta::AssetAction, "Solve From Scan")
      .meta(PhMeta::Description,
            "Solves from the Structured Light asset's last scan of something "
            "with depth, with no board: give the Baseline first.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("clearViews", &PhProjectorCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views")
      .meta(PhMeta::WorkflowStep, "capture");
}
