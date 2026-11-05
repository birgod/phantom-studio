#include "PhProjectorCalibratorResource.hpp"
#include "PhCalibrationBoardResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhCalibrationSolve.hpp"
#include "PhEngine.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhStructuredLightResource.hpp"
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
  return PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
}

} // namespace

struct PhProjectorCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhResourceClaim<PhCalibrationBoardResource> printed;
  PhResourceClaim<PhCalibrationBoardResource> projected;
  PhSharedRef<PhStructuredLightResource> scanner;
  int minCorners = 12;
  std::atomic<bool> scanInProgress{false};
  std::vector<PhProjectorView> views;
  PhCameraIntrinsics intrinsics;
  PhMatrix4f opticalFromCamera = PhMatrix4f::Identity();
  double rms = 0.0;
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

PhSharedRef<PhStructuredLightResource>
PhProjectorCalibratorResource::getStructuredLight() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scanner;
}
void PhProjectorCalibratorResource::setStructuredLight(
    PhSharedRef<PhStructuredLightResource> scanner) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->scanner = std::move(scanner);
  }
  notifyPropertyChanged("structuredLight");
}

PhSharedRef<PhCalibrationBoardResource>
PhProjectorCalibratorResource::getPrintedBoard() const {
  return _impl->printed.shared();
}
void PhProjectorCalibratorResource::setPrintedBoard(
    PhSharedRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->printed.set(board.shared());
  }
  notifyPropertyChanged("printedBoard");
}

PhSharedRef<PhCalibrationBoardResource>
PhProjectorCalibratorResource::getProjectedBoard() const {
  return _impl->projected.shared();
}
void PhProjectorCalibratorResource::setProjectedBoard(
    PhSharedRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->projected.set(board.shared());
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
      say("Each of the two boards would be read as the other. Give the "
          "projected board another dictionary, or another pattern.");
      return false;
    }
    if (projected &&
        projected->getSizing() != PhCalibrationBoardSizing::Screen) {
      say("The projected board has to be sized for a Screen, so its pixels are "
          "known.");
      return false;
    }
  }
  const std::vector<PhBoardDetection> found = detections();
  if (found.size() < 2) {
    say("Choose both boards, and show them to the camera.");
    return false;
  }
  const auto corners = [](const PhBoardDetection &d) {
    return static_cast<int>(d.ids.size());
  };
  const int least = _impl->minCorners;
  if (corners(found[0]) < least || corners(found[1]) < least) {
    say(std::format("{} printed and {} projected corners in view; a view needs "
                    "{} of each.",
                    corners(found[0]), corners(found[1]), least));
    return false;
  }
  size_t count;
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.push_back({phBoardViewOf(found[0]), phBoardViewOf(found[1])});
    count = _impl->views.size();
  }
  say(count < kFewestViews
          ? std::format("{} views. Move and tilt the surface between each.",
                        count)
          : std::format("{} views. Solve when there are enough angles.",
                        count));
  notifyPropertyChanged("views");
  return true;
}

bool PhProjectorCalibratorResource::scanView() {
  auto *server = calibrationServer();
  PhSharedRef<PhStructuredLightResource> scanner;
  bool hasPrinted;
  {
    std::lock_guard lock(_impl->mutex);
    scanner = _impl->scanner;
    hasPrinted = _impl->printed.get() != nullptr;
  }
  if (!server || !server->hasProvider()) {
    say("Nothing here can find a board: enable the OpenCV plugin.");
    return false;
  }
  if (!scanner.get() || !hasPrinted) {
    say("Choose a printed board and a Structured Light asset.");
    return false;
  }
  say("Scanning: hold the surface still.");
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
        say(std::format("Scanned, but {} corners of the printed board could be "
                        "found; a view needs {}.",
                        found.ids.size(), least));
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
        say(std::format("{} views, the last of {} points. Move and tilt the "
                        "surface between each.",
                        views, count));
        notifyPropertyChanged("views");
      }
    } else {
      say("The scan did not work: " + scanning->getStatus());
    }
    _impl->scanInProgress = false;
  });
  if (!started) {
    _impl->scanInProgress = false;
    say("A scan is already running.");
    return false;
  }
  return true;
}

void PhProjectorCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->intrinsics = {};
  }
  say("Views cleared.");
  notifyPropertyChanged("views");
}

bool PhProjectorCalibratorResource::solve() {
  auto *server = calibrationServer();
  if (!server || !server->hasProvider()) {
    say("Nothing here can solve: enable the OpenCV plugin.");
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
    say("Choose the printed board.");
    return false;
  }
  if (views.size() < kFewestViews) {
    say(std::format("Solving needs at least {} views.", kFewestViews));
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
      say("These views were scanned at different sizes.");
      return false;
    }
    width = view.scanWidth;
    height = view.scanHeight;
  }
  if (anyBoards) {
    if (!projectedResource) {
      say("Choose the projected board.");
      return false;
    }
    if (projectedResource->getSizing() != PhCalibrationBoardSizing::Screen) {
      say("The projected board has to be sized to the projector's screen.");
      return false;
    }
    if (width != 0 && (width != projectedResource->getScreenWidth() ||
                       height != projectedResource->getScreenHeight())) {
      say("The scans and the projected board are of different sizes.");
      return false;
    }
    width = projectedResource->getScreenWidth();
    height = projectedResource->getScreenHeight();
  }

  // Each view: where the surface is, from the printed board, and then where on
  // it each thrown corner fell.
  std::vector<PhCalibrationView> thrown;
  std::vector<PhMatrix4f> opticalFromSurface;
  for (const PhProjectorView &view : views) {
    const PhCameraIntrinsics camera =
        cameraLens(view.printed.width, view.printed.height);
    if (!camera.isValid()) {
      say("The camera's lens is not known: solve it with a Lens Calibrator.");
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
    }
  }
  if (thrown.size() < kFewestViews) {
    say("Too few views could be used: is the camera's lens the right one?");
    return false;
  }

  PhIntrinsicsOptions options;
  options.noDistortion = true;
  const PhIntrinsicsSolution lens =
      server->solveIntrinsics(thrown, width, height, options);
  if (!lens.solved) {
    say("Could not solve: " + lens.error);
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
    say("Could not place the projector.");
    return false;
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->intrinsics = lens.intrinsics;
    _impl->opticalFromCamera = phAveragePose(relations);
    _impl->rms = lens.rms;
  }
  say(std::format("Solved: {:.3f} px from {} views.", lens.rms, thrown.size()));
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
      .property("projectedBoard",
                &PhProjectorCalibratorResource::getProjectedBoard,
                &PhProjectorCalibratorResource::setProjectedBoard)
      .meta(PhMeta::Description,
            "The board the projector shows, sized to its screen, with another "
            "dictionary than the printed one. Show it through the projector's "
            "output on a Sprite.")
      .property("structuredLight",
                &PhProjectorCalibratorResource::getStructuredLight,
                &PhProjectorCalibratorResource::setStructuredLight)
      .meta(PhMeta::Description,
            "Scans what the projector puts on the printed board, instead of "
            "showing a projected board: thousands of points in place of some "
            "dozens, and the surface has to hold still through each.")
      .property("minCorners", &PhProjectorCalibratorResource::getMinCorners,
                &PhProjectorCalibratorResource::setMinCorners)
      .meta(PhMeta::Min, 4)
      .property("views", &PhProjectorCalibratorResource::getViews,
                &PhProjectorCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("viewCount",
                         &PhProjectorCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("solution",
                         &PhProjectorCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .method("capture", &PhProjectorCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description, "Counts what is in view now.")
      .method("scanView", &PhProjectorCalibratorResource::scanView)
      .meta(PhMeta::AssetAction, "Scan View")
      .meta(PhMeta::Description,
            "Scans the surface through the Structured Light asset, and counts "
            "what it finds on the printed board. Hold it still until it says.")
      .method("solve", &PhProjectorCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .method("clearViews", &PhProjectorCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views");
}
