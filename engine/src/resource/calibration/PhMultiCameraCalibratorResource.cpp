#include "resource/calibration/PhMultiCameraCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "calibration/PhCalibrationSolve.hpp"
#include "core/PhImage.hpp"
#include "device/sensor/PhCameraCapture.hpp"
#include "device/sensor/PhSensor.hpp"
#include "device/sensor/PhSensors.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "resource/calibration/PhLensCalibratorResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr double kLongestWaitForPictures = 5.0;
constexpr int kTileWidth = 320;
constexpr double kBetweenLooks = 0.3; // seconds between finding the board
constexpr int kEdge = 4;              // pixels of each tile's coloured edge

PhCalibrationServer *calibrationServer() {
  return PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
}

std::string listOf(const std::vector<size_t> &numbers) {
  std::string out;
  for (size_t n : numbers)
    out += (out.empty() ? "" : ", ") + std::to_string(n + 1);
  return out;
}

// Each camera's picture side by side, scaled to one width, edged green while
// it sees the board and red while it does not (grey before anyone has looked).
std::shared_ptr<PhImage>
mosaicOf(const std::vector<std::shared_ptr<const PhImage>> &pictures,
         const std::vector<int> &seeing) {
  const size_t count = pictures.size();
  const int columns = static_cast<int>(std::ceil(std::sqrt(count)));
  const int rows = static_cast<int>((count + columns - 1) / columns);
  int tileHeight = kTileWidth * 9 / 16;
  for (const auto &picture : pictures)
    if (picture && picture->width() > 0) {
      tileHeight = kTileWidth * picture->height() / picture->width();
      break;
    }
  auto out = std::make_shared<PhImage>(columns * kTileWidth, rows * tileHeight,
                                       PhPixelFormat::RGBA8);
  out->fill(20, 20, 20, 255);
  for (size_t i = 0; i < count; ++i) {
    const int left = static_cast<int>(i % columns) * kTileWidth;
    const int top = static_cast<int>(i / columns) * tileHeight;
    const auto &picture = pictures[i];
    if (picture && picture->format() == PhPixelFormat::RGBA8)
      for (int y = 0; y < tileHeight; ++y)
        for (int x = 0; x < kTileWidth; ++x) {
          const int sx = x * picture->width() / kTileWidth;
          const int sy = y * picture->height() / tileHeight;
          if (sy >= picture->height())
            continue;
          const uint8_t *from =
              picture->data() +
              (static_cast<size_t>(sy) * picture->width() + sx) * 4;
          uint8_t *to =
              out->data() +
              (static_cast<size_t>(top + y) * out->width() + left + x) * 4;
          std::copy_n(from, 4, to);
        }
    const uint8_t edge[3] = {static_cast<uint8_t>(seeing[i] < 0 ? 90
                                                  : seeing[i]   ? 40
                                                                : 220),
                             static_cast<uint8_t>(seeing[i] < 0 ? 90
                                                  : seeing[i]   ? 210
                                                                : 40),
                             static_cast<uint8_t>(seeing[i] < 0 ? 90 : 40)};
    for (int y = 0; y < tileHeight; ++y)
      for (int x = 0; x < kTileWidth; ++x) {
        if (x >= kEdge && x < kTileWidth - kEdge && y >= kEdge &&
            y < tileHeight - kEdge)
          continue;
        uint8_t *to =
            out->data() +
            (static_cast<size_t>(top + y) * out->width() + left + x) * 4;
        to[0] = edge[0];
        to[1] = edge[1];
        to[2] = edge[2];
      }
  }
  return out;
}

} // namespace

struct PhMultiCameraCalibratorResource::Impl {
  PhMultiCameraCalibratorResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Picture");

  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhSensorSourceResource>> cameras;
  std::vector<std::shared_ptr<PhLensCalibratorResource>> lenses;
  std::string sensor;
  PhRef<PhCalibrationBoardResource> board;
  int minCorners = 6;
  std::vector<PhCameraGroupView> views;
  std::vector<PhMatrix4f> fromFirst;
  double rms = 0.0;
  std::vector<double> cameraErrors;
  std::vector<double> viewErrors;
  std::string solution;

  std::jthread preview;
  std::jthread job;
  std::atomic<bool> busy{false};
  std::atomic<uint64_t> captured{0};

  void say(PhDiagnostic diagnostic) {
    owner->status().report(std::move(diagnostic));
  }

  std::vector<std::shared_ptr<PhCameraSensor>> findPictures() {
    std::lock_guard lock(mutex);
    std::vector<std::shared_ptr<PhCameraSensor>> found;
    for (const auto &camera : cameras)
      found.push_back(camera ? camera->find<PhCameraSensor>(sensor) : nullptr);
    return found;
  }

  bool runCapture(const std::stop_token &stop) {
    PhCalibrationBoard asked;
    size_t count;
    int fewest;
    bool hasBoard = false;
    {
      std::lock_guard lock(mutex);
      count = cameras.size();
      fewest = minCorners;
      if (auto *chosen = board.get()) {
        asked = chosen->getBoard();
        hasBoard = true;
      }
    }
    if (!hasBoard) {
      say(PhDiagnostic::info("Choose the board."));
      return false;
    }
    if (count < 2) {
      say(PhDiagnostic::info("Choose two cameras at least."));
      return false;
    }
    auto *server = calibrationServer();
    if (!server || !server->hasProvider()) {
      say(PhDiagnostic::error(
          "Nothing here can find a board: this needs a calibration plugin "
          "(PhantomOpenCV)."));
      return false;
    }
    say(PhDiagnostic::info("Waiting for every camera's picture."));
    const auto frames =
        phNextCameraFrames(stop, findPictures(), kLongestWaitForPictures);
    if (stop.stop_requested())
      return false;
    PhCameraGroupView view;
    std::vector<size_t> seeing;
    std::vector<size_t> silent;
    for (size_t c = 0; c < frames.size(); ++c) {
      const auto picture =
          frames[c] ? phSensorPicture(*frames[c], PhSensorViewParams{})
                    : nullptr;
      if (!picture) {
        silent.push_back(c);
        view.cameras.emplace_back();
        continue;
      }
      PhBoardDetection found = server->detectBoard(*picture, asked);
      found.width = picture->width();
      found.height = picture->height();
      if (static_cast<int>(found.ids.size()) < fewest) {
        PhBoardView none;
        none.width = picture->width();
        none.height = picture->height();
        view.cameras.push_back(none);
        continue;
      }
      seeing.push_back(c);
      view.cameras.push_back(phBoardViewOf(found));
    }
    if (!silent.empty()) {
      say(PhDiagnostic::warning("No picture from camera " + listOf(silent) +
                                "."));
      return false;
    }
    if (seeing.size() < 2) {
      say(PhDiagnostic::warning(
          seeing.empty() ? std::string("No camera sees the board.")
                         : "Only camera " + listOf(seeing) +
                               " sees the board: hold it where two or more "
                               "do."));
      return false;
    }
    size_t total;
    {
      std::lock_guard lock(mutex);
      views.push_back(std::move(view));
      total = views.size();
    }
    ++captured;
    owner->notifyPropertyChanged("views");
    say(PhDiagnostic::ok(
        std::format("Captured place {}: cameras {} see the board.", total,
                    listOf(seeing))));
    return true;
  }

  void runPreview(std::stop_token stop) {
    PhThread::setCurrentThreadName("Multi-Camera");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    std::vector<int> seeing;
    auto lastLook = Clock::now() - std::chrono::seconds(1);
    while (!stop.stop_requested()) {
      const auto sensors = findPictures();
      if (sensors.empty()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        continue;
      }
      std::vector<std::shared_ptr<const PhImage>> pictures;
      for (const auto &sensor : sensors) {
        const auto frame = sensor ? sensor->latest() : nullptr;
        pictures.push_back(frame ? phSensorPicture(*frame, PhSensorViewParams{})
                                 : nullptr);
      }
      seeing.resize(pictures.size(), -1);
      if (std::chrono::duration<double>(Clock::now() - lastLook).count() >=
          kBetweenLooks) {
        lastLook = Clock::now();
        PhCalibrationBoard asked;
        bool hasBoard = false;
        int fewest;
        {
          std::lock_guard lock(mutex);
          if (auto *chosen = board.get()) {
            asked = chosen->getBoard();
            hasBoard = true;
          }
          fewest = minCorners;
        }
        auto *server = calibrationServer();
        for (size_t c = 0; c < pictures.size(); ++c)
          seeing[c] =
              !hasBoard || !server || !server->hasProvider() || !pictures[c]
                  ? -1
                  : static_cast<int>(
                        server->detectBoard(*pictures[c], asked).ids.size()) >=
                        fewest;
      }
      PhCameraFrame out;
      out.image = mosaicOf(pictures, seeing);
      output->publish(std::move(out));
      owner->setStreaming(true);
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    owner->setStreaming(false);
  }
};

PhMultiCameraCalibratorResource::PhMultiCameraCalibratorResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->output});
  status().info("Not solved.");
}

PhMultiCameraCalibratorResource::~PhMultiCameraCalibratorResource() {
  _impl->job.request_stop();
  if (_impl->job.joinable())
    _impl->job.join();
  if (_impl->preview.joinable()) {
    _impl->preview.request_stop();
    _impl->preview.join();
  }
}

std::vector<std::shared_ptr<PhSensorSourceResource>>
PhMultiCameraCalibratorResource::getCameras() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cameras;
}

void PhMultiCameraCalibratorResource::setCameras(
    const std::vector<std::shared_ptr<PhSensorSourceResource>> &all) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->cameras = all;
  }
  notifyPropertyChanged("cameras");
}

std::vector<std::shared_ptr<PhLensCalibratorResource>>
PhMultiCameraCalibratorResource::getLenses() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lenses;
}

void PhMultiCameraCalibratorResource::setLenses(
    const std::vector<std::shared_ptr<PhLensCalibratorResource>> &lenses) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lenses = lenses;
  }
  notifyPropertyChanged("lenses");
}

const std::string &PhMultiCameraCalibratorResource::getSensor() const {
  return _impl->sensor;
}

void PhMultiCameraCalibratorResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

PhRef<PhCalibrationBoardResource>
PhMultiCameraCalibratorResource::getBoard() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->board;
}

void PhMultiCameraCalibratorResource::setBoard(
    PhRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->board = std::move(board);
  }
  notifyPropertyChanged("board");
}

int PhMultiCameraCalibratorResource::getMinCorners() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->minCorners;
}

void PhMultiCameraCalibratorResource::setMinCorners(int corners) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->minCorners = std::max(corners, 4);
  }
  notifyPropertyChanged("minCorners");
}

std::vector<PhCameraGroupView>
PhMultiCameraCalibratorResource::getViews() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->views;
}

void PhMultiCameraCalibratorResource::setViews(
    const std::vector<PhCameraGroupView> &views) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views = views;
  }
  notifyPropertyChanged("views");
}

int PhMultiCameraCalibratorResource::getViewCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->views.size());
}

bool PhMultiCameraCalibratorResource::capture(std::function<void(bool)> done) {
  if (_impl->busy.exchange(true))
    return false;
  if (_impl->job.joinable())
    _impl->job.join();
  _impl->job = std::jthread(
      [impl = _impl.get(), done = std::move(done)](std::stop_token stop) {
        PhThread::setCurrentThreadName("Capturing");
        const bool worked = impl->runCapture(stop);
        if (done)
          done(worked);
        impl->busy = false;
      });
  return true;
}

bool PhMultiCameraCalibratorResource::captureAndWait() {
  const uint64_t before = _impl->captured;
  if (!capture())
    return false;
  _impl->job.join();
  return _impl->captured != before;
}

bool PhMultiCameraCalibratorResource::solve() {
  std::vector<PhCameraGroupView> views;
  std::vector<std::shared_ptr<PhLensCalibratorResource>> chosen;
  PhCalibrationBoard asked;
  size_t count;
  {
    std::lock_guard lock(_impl->mutex);
    views = _impl->views;
    chosen = _impl->lenses;
    count = _impl->cameras.size();
    if (auto *b = _impl->board.get())
      asked = b->getBoard();
  }
  if (count < 2) {
    _impl->say(PhDiagnostic::info("Choose two cameras at least."));
    return false;
  }
  if (views.empty()) {
    _impl->say(PhDiagnostic::info("Capture first."));
    return false;
  }
  auto *server = calibrationServer();
  if (!server || !server->hasProvider()) {
    _impl->say(PhDiagnostic::error(
        "Nothing here can place a board: this needs a calibration "
        "plugin (PhantomOpenCV)."));
    return false;
  }

  // Each camera's lens, on the grid it captured on.
  std::vector<PhCameraIntrinsics> lenses(count);
  for (size_t c = 0; c < count; ++c) {
    if (c < chosen.size() && chosen[c])
      lenses[c] = chosen[c]->getIntrinsics();
    if (!lenses[c].isValid()) {
      _impl->say(PhDiagnostic::error(std::format(
          "Camera {}'s lens is not known: choose its solved Lens Calibrator.",
          c + 1)));
      return false;
    }
    for (const PhCameraGroupView &view : views)
      if (c < view.cameras.size() && view.cameras[c].width > 0) {
        lenses[c] =
            lenses[c].filling(view.cameras[c].width, view.cameras[c].height);
        break;
      }
  }

  // What each camera saw at each place, and where the board was from it.
  std::vector<std::vector<PhCalibrationView>> seen(views.size());
  std::vector<std::vector<PhMatrix4f>> poses(views.size());
  for (size_t v = 0; v < views.size(); ++v) {
    seen[v].resize(count);
    poses[v].assign(count, PhMatrix4f::Identity());
    for (size_t c = 0; c < count && c < views[v].cameras.size(); ++c) {
      const PhBoardView &one = views[v].cameras[c];
      PhCalibrationView view;
      for (size_t i = 0; i < one.ids.size(); ++i) {
        view.objectPoints.push_back(asked.pointPosition(one.ids[i]));
        view.imagePoints.emplace_back(one.pixels[2 * i], one.pixels[2 * i + 1]);
      }
      if (view.objectPoints.size() < 4)
        continue;
      const PhPoseSolution pose = server->solvePose(lenses[c], view);
      if (!pose.solved)
        continue;
      poses[v][c] = pose.opticalFromObject;
      seen[v][c] = std::move(view);
    }
  }

  const PhCameraGroupSolution found = phSolveCameraGroup(lenses, seen, poses);
  if (!found.solved) {
    _impl->say(PhDiagnostic::error("Could not solve: " + found.error + "."));
    return false;
  }
  std::string said =
      std::format("{:.3f} px over {} places.", found.rms, views.size());
  for (size_t c = 1; c < count; ++c) {
    const Eigen::Matrix4f pose = found.fromFirst[c].toEigen();
    const Eigen::Vector3f centre =
        -(pose.topLeftCorner<3, 3>().transpose() * pose.topRightCorner<3, 1>());
    said += std::format(" Camera {}: {:.3f} px, {:.3f} m from camera 1.", c + 1,
                        found.cameraRms[c], centre.norm());
  }
  {
    std::lock_guard lock(_impl->mutex);
    _impl->fromFirst = found.fromFirst;
    _impl->rms = found.rms;
    _impl->cameraErrors = found.cameraRms;
    _impl->viewErrors = found.viewRms;
    _impl->solution = said;
  }
  _impl->say(PhDiagnostic::ok("Solved: " + said));
  notifyPropertyChanged("placements");
  notifyPropertyChanged("solution");
  return true;
}

void PhMultiCameraCalibratorResource::removeWorstView() {
  size_t worst = 0;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->viewErrors.empty() ||
        _impl->viewErrors.size() != _impl->views.size()) {
      status().info("Solve first: which place fits worst is not known yet.");
    } else {
      worst = static_cast<size_t>(
          std::max_element(_impl->viewErrors.begin(), _impl->viewErrors.end()) -
          _impl->viewErrors.begin());
      _impl->views.erase(_impl->views.begin() +
                         static_cast<std::ptrdiff_t>(worst));
      _impl->viewErrors.clear();
      worst += 1;
    }
  }
  if (!worst) {
    notifyPropertyChanged("status");
    return;
  }
  notifyPropertyChanged("views");
  if (solve())
    _impl->say(PhDiagnostic::ok(
        std::format("Dropped place {}. Solved: {}", worst, getSolution())));
}

void PhMultiCameraCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->viewErrors.clear();
  }
  _impl->say(PhDiagnostic::info("Cleared."));
  notifyPropertyChanged("views");
}

bool PhMultiCameraCalibratorResource::hasSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->fromFirst.size() >= 2;
}

PhMatrix4f PhMultiCameraCalibratorResource::getFromFirst(int camera) const {
  std::lock_guard lock(_impl->mutex);
  if (camera < 0 || static_cast<size_t>(camera) >= _impl->fromFirst.size())
    return PhMatrix4f::Identity();
  return _impl->fromFirst[static_cast<size_t>(camera)];
}

std::vector<float> PhMultiCameraCalibratorResource::getPlacements() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<float> out;
  for (const PhMatrix4f &pose : _impl->fromFirst)
    for (int r = 0; r < 4; ++r)
      for (int c = 0; c < 4; ++c)
        out.push_back(pose(r, c));
  return out;
}

void PhMultiCameraCalibratorResource::setPlacements(
    const std::vector<float> &values) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->fromFirst.clear();
    for (size_t i = 0; i + 15 < values.size(); i += 16) {
      PhMatrix4f pose = PhMatrix4f::Identity();
      for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
          pose(r, c) = values[i + static_cast<size_t>(4 * r + c)];
      _impl->fromFirst.push_back(pose);
    }
  }
  notifyPropertyChanged("placements");
}

double PhMultiCameraCalibratorResource::getRms() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->rms;
}

void PhMultiCameraCalibratorResource::setRms(double rms) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->rms = rms;
  }
  notifyPropertyChanged("rms");
}

std::vector<double> PhMultiCameraCalibratorResource::getCameraErrors() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->cameraErrors;
}

std::vector<double> PhMultiCameraCalibratorResource::getViewErrors() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->viewErrors;
}

int PhMultiCameraCalibratorResource::indexOfLens(
    const PhLensCalibratorResource *lens) const {
  std::lock_guard lock(_impl->mutex);
  if (!lens)
    return -1;
  for (size_t i = 0; i < _impl->lenses.size(); ++i)
    if (_impl->lenses[i].get() == lens)
      return static_cast<int>(i);
  return -1;
}

std::string PhMultiCameraCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->solution;
}

void PhMultiCameraCalibratorResource::onEnable() {
  _impl->preview = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->runPreview(stop); });
}

void PhMultiCameraCalibratorResource::onDisable() {
  if (_impl->preview.joinable()) {
    _impl->preview.request_stop();
    _impl->preview.join();
  }
}

std::vector<PhWorkflowStep> PhMultiCameraCalibratorResource::getSteps() const {
  const auto cameras = getCameras();
  const auto lenses = getLenses();
  const bool setUp = cameras.size() >= 2 && lenses.size() == cameras.size() &&
                     getBoard().get();
  const int views = getViewCount();
  return {
      {"setup",
       "Cameras and Lenses",
       "The cameras, and in the same order the Lens Calibrator of each, "
       "solved and applied to its camera in the scene.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"capture",
       "Capture Views",
       "Hold the board where two or more cameras see it, near and tilted, "
       "for each pair of cameras that meet.",
       phWorkflowState(setUp, views > 0),
       {},
       {}},
      {"solve",
       "Solve",
       "Every camera from the first.",
       phWorkflowState(views > 0, hasSolution()),
       {},
       {}},
      {"apply",
       "Apply",
       "Puts a camera where it is from the first: the camera of one of the "
       "lenses above.",
       phWorkflowState(hasSolution(), false),
       "CameraComponent3d",
       {"PlaceCameraFromGroupCommand"}},
  };
}

PH_REGISTRATION {
  using R = PhMultiCameraCalibratorResource;
  PhType<R>("MultiCameraCalibratorResource")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhWorkflowResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "camera-plus")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Multi-Camera Calibrator"))
      .property("cameras", &R::getCameras, &R::setCameras)
      .meta(PhMeta::RefElement, "SensorSourceResource")
      .meta(PhMeta::Description,
            "The cameras, the first of which the others are placed from.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("lenses", &R::getLenses, &R::setLenses)
      .meta(PhMeta::RefElement, "LensCalibratorResource")
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Each camera's solved Lens Calibrator, in the same order. A "
            "camera in the scene is matched to its place here by the Lens "
            "Calibrator it has.")
      .meta(PhMeta::WorkflowStep, "setup")
      .property(
          "sensor", [](const R &r) { return r.getSensor(); },
          [](R &r, const std::string &v) { r.setSensor(v); })
      .meta(PhMeta::Description, "Each camera's picture. Empty is its first.")
      .property("board", &R::getBoard, &R::setBoard)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::WorkflowStep, "setup")
      .property("minCorners", &R::getMinCorners, &R::setMinCorners)
      .meta(PhMeta::Min, 4)
      .meta(PhMeta::Description,
            "The fewest corners a camera has to see for its picture of a "
            "place to count.")
      .meta(PhMeta::WorkflowStep, "capture")
      .property("views", &R::getViews, &R::setViews)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("viewCount", &R::getViewCount)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("placements", &R::getPlacements, &R::setPlacements)
      .meta(PhMeta::EditorVisible, false)
      .property("rms", &R::getRms, &R::setRms)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("cameraErrors", &R::getCameraErrors)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("viewErrors", &R::getViewErrors)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("solution", &R::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .method("startCapture", &R::startCapture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description,
            "Takes every camera's picture now, and keeps what two or more see "
            "of the board. Hold it still.")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("captureAndWait", &R::captureAndWait)
      .method("solve", &R::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("removeWorstView", &R::removeWorstView)
      .meta(PhMeta::AssetAction, "Remove Worst View")
      .meta(PhMeta::Description,
            "Drops the place the last solution fitted worst, and solves again.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("clearViews", &R::clearViews)
      .meta(PhMeta::AssetAction, "Clear")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("getFromFirst", &R::getFromFirst)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Optical frame of the first camera -> camera N's, from 0.");
}
