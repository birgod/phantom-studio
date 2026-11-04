#include "PhProjectorCalibratorResource.hpp"
#include "PhCalibrationBoardResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhCalibrationSolve.hpp"
#include "PhEngine.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include <algorithm>
#include <cmath>
#include <format>
#include <mutex>

namespace {

constexpr size_t kFewestViews = 4;

PhCalibrationServer *calibrationServer() {
  return PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
}

} // namespace

struct PhProjectorCalibratorResource::Impl {
  mutable std::mutex mutex;
  PhResourceRef<PhCalibrationBoardResource> printed;
  PhResourceRef<PhCalibrationBoardResource> projected;
  int minCorners = 12;
  std::vector<PhProjectorView> views;
  PhCameraIntrinsics intrinsics;
  PhMatrix4f opticalFromCamera = PhMatrix4f::Identity();
  double rms = 0.0;
};

PhProjectorCalibratorResource::PhProjectorCalibratorResource()
    : _impl(std::make_shared<Impl>()) {}

PhProjectorCalibratorResource::~PhProjectorCalibratorResource() = default;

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
  if (!printed || !projected)
    return {};
  return {printed->getBoard(), projected->getBoard()};
}

bool PhProjectorCalibratorResource::capture() {
  // Neither fails by itself: one reads the printed markers as the thrown ones
  // and the answer is simply wrong, the other has no pixels to solve from.
  {
    std::lock_guard lock(_impl->mutex);
    auto *printed = _impl->printed.get();
    auto *projected = _impl->projected.get();
    if (printed && projected &&
        printed->getBoard().dictionary == projected->getBoard().dictionary) {
      say("The two boards share a dictionary, so each would be read as the "
          "other. Give the projected board another one.");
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
  if (!printedResource || !projectedResource) {
    say("Choose both boards.");
    return false;
  }
  if (views.size() < kFewestViews) {
    say(std::format("Solving needs at least {} views.", kFewestViews));
    return false;
  }
  const PhCalibrationBoard printed = printedResource->getBoard();
  if (projectedResource->getSizing() != PhCalibrationBoardSizing::Screen) {
    say("The projected board has to be sized to the projector's screen.");
    return false;
  }
  const int width = projectedResource->getScreenWidth();
  const int height = projectedResource->getScreenHeight();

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
      seen.objectPoints.push_back(printed.cornerPosition(view.printed.ids[i]));
      seen.imagePoints.emplace_back(view.printed.pixels[2 * i],
                                    view.printed.pixels[2 * i + 1]);
    }
    const PhPoseSolution pose = server->solvePose(camera, seen);
    if (!pose.solved)
      continue;
    PhCalibrationView onSurface;
    for (size_t i = 0; i < view.projected.ids.size(); ++i) {
      PhVector2f source;
      PhVector3f place;
      if (projectedResource->screenPixelOfCorner(view.projected.ids[i],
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
      .property("projected", &PhProjectorView::projected);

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
      .method("solve", &PhProjectorCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .method("clearViews", &PhProjectorCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views");
}
