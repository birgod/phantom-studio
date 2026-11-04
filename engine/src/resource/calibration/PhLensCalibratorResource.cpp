#include "PhLensCalibratorResource.hpp"
#include "PhCalibrationBoardResource.hpp"
#include "PhCalibrationServer.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <limits>
#include <mutex>
#include <thread>

namespace {

constexpr int kCoverageColumns = 16;
constexpr int kCoverageRows = 9;
// A view counts as new when it is this far from every other, or its shape this
// different, as a share of the diagonal.
constexpr float kNewViewShare = 0.05f;
constexpr float kNewShapeShare = 0.01f;
// A board holds still when its corners move less than this between pictures.
constexpr float kStillPixels = 1.5f;
constexpr int64_t kStillNs = 400'000'000;
constexpr size_t kFewestViews = 3;
constexpr size_t kEnoughViews = 10;
// How long the answer to something asked for stays up, before the state of
// things comes back. The detection loop would otherwise replace it at once.
constexpr int64_t kNoteNs = 5'000'000'000;
constexpr int64_t kNoteUntilCleared = std::numeric_limits<int64_t>::max();

PhCalibrationServer *calibrationServer() {
  return PhEngine::getInstance().getSubsystem<PhCalibrationServer>();
}

struct Painter {
  uint8_t *pixels;
  int width;
  int height;

  void put(int x, int y, const std::array<uint8_t, 3> &color) const {
    if (x < 0 || y < 0 || x >= width || y >= height)
      return;
    uint8_t *p = pixels + (static_cast<size_t>(y) * width + x) * 4;
    std::copy(color.begin(), color.end(), p);
    p[3] = 255;
  }

  void cross(float cx, float cy, int size,
             const std::array<uint8_t, 3> &color) const {
    const int x = static_cast<int>(std::lround(cx));
    const int y = static_cast<int>(std::lround(cy));
    for (int i = -size; i <= size; ++i) {
      put(x + i, y, color);
      put(x, y + i, color);
    }
  }

  // Lifts a cell of the frame towards green, so what is still uncovered shows.
  void tint(int cellX, int cellY) const {
    const int left = cellX * width / kCoverageColumns;
    const int right = (cellX + 1) * width / kCoverageColumns;
    const int top = cellY * height / kCoverageRows;
    const int bottom = (cellY + 1) * height / kCoverageRows;
    for (int y = top; y < bottom; ++y)
      for (int x = left; x < right; ++x) {
        uint8_t *p = pixels + (static_cast<size_t>(y) * width + x) * 4;
        p[0] = static_cast<uint8_t>(p[0] * 3 / 4);
        p[1] = static_cast<uint8_t>(p[1] * 3 / 4 + 64);
        p[2] = static_cast<uint8_t>(p[2] * 3 / 4);
      }
  }
};

std::array<bool, kCoverageColumns * kCoverageRows>
coverageOf(const std::vector<PhBoardView> &views) {
  std::array<bool, kCoverageColumns * kCoverageRows> cells{};
  for (const PhBoardView &view : views) {
    if (view.width <= 0 || view.height <= 0)
      continue;
    for (size_t i = 0; i + 1 < view.pixels.size(); i += 2) {
      const int x = std::clamp(
          static_cast<int>(view.pixels[i] * kCoverageColumns / view.width), 0,
          kCoverageColumns - 1);
      const int y = std::clamp(
          static_cast<int>(view.pixels[i + 1] * kCoverageRows / view.height), 0,
          kCoverageRows - 1);
      cells[y * kCoverageColumns + x] = true;
    }
  }
  return cells;
}

std::shared_ptr<PhImage>
annotated(const PhImage &source, const PhBoardDetection &detection,
          const std::array<bool, kCoverageColumns * kCoverageRows> &coverage) {
  auto image = std::make_shared<PhImage>(source.width(), source.height(),
                                         PhPixelFormat::RGBA8);
  std::memcpy(image->data(), source.data(), image->totalBytes());
  const Painter painter{image->data(), image->width(), image->height()};
  for (int y = 0; y < kCoverageRows; ++y)
    for (int x = 0; x < kCoverageColumns; ++x)
      if (coverage[y * kCoverageColumns + x])
        painter.tint(x, y);
  const int size = std::max(3, image->width() / 160);
  for (const PhVector2f &pixel : detection.pixels)
    painter.cross(pixel.x(), pixel.y(), size, {255, 40, 200});
  return image;
}

} // namespace

struct PhLensCalibratorResource::Impl {
  PhLensCalibratorResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Annotated");

  mutable std::mutex mutex;
  PhResourceRef<PhDeviceResource> camera;
  std::string sensor;
  PhSharedRef<PhCalibrationBoardResource> board;
  PhIntrinsicsOptions options;
  bool autoCapture = true;
  int minCorners = 12;
  std::vector<PhBoardView> views;
  PhCameraIntrinsics intrinsics;
  double rms = 0.0;
  std::vector<double> viewRms;
  PhBoardDetection latest;
  std::string status = "Not in use.";
  std::string note;
  int64_t noteUntilNs = 0;

  std::jthread worker;
  std::jthread solver;
  std::atomic<bool> solving{false};

  // Called with `mutex` held. Whether it changed: only then is anyone told,
  // since telling rebuilds the rows in the property panel.
  bool setStatus(std::string text) {
    if (status == text)
      return false;
    status = std::move(text);
    return true;
  }
  void report(std::string text) {
    bool changed;
    {
      std::lock_guard lock(mutex);
      changed = setStatus(std::move(text));
    }
    if (changed)
      owner->notifyPropertyChanged("status");
  }
  // The answer to something asked for. Called with `mutex` held.
  void say(std::string text, int64_t forNs = kNoteNs) {
    note = std::move(text);
    noteUntilNs = forNs == kNoteUntilCleared ? kNoteUntilCleared
                                             : PhFrameStamp::now() + forNs;
  }
  // Whether a note has just run out. Called with `mutex` held.
  bool noteRanOut() {
    if (noteUntilNs == 0 || PhFrameStamp::now() < noteUntilNs)
      return false;
    note.clear();
    noteUntilNs = 0;
    return true;
  }

  std::string viewsStatus() const {
    if (intrinsics.isValid())
      return std::format("Solved: {:.3f} px from {} views.", rms, views.size());
    if (views.empty())
      return "Show the board to the camera, all over the picture.";
    if (views.size() < kEnoughViews)
      return std::format(
          "{} views. Keep going: tilted, and near the corners of "
          "the picture.",
          views.size());
    return std::format("{} views. Solve once the picture is covered.",
                       views.size());
  }

  // A view to keep, or why not. Called with `mutex` held.
  std::string refuse(const PhBoardDetection &detection) const {
    if (detection.ids.empty())
      return "There is no board in view.";
    if (static_cast<int>(detection.ids.size()) < minCorners)
      return std::format("Only {} corners in view; a view needs {}.",
                         detection.ids.size(), minCorners);
    if (!views.empty() && (views.front().width != detection.width ||
                           views.front().height != detection.height))
      return std::format("The picture is {}x{} now, but the views are {}x{}. "
                         "Clear them to start again.",
                         detection.width, detection.height, views.front().width,
                         views.front().height);
    return {};
  }

  bool isNewView(const PhBoardView &view) const {
    const float diagonal = std::hypot(static_cast<float>(view.width),
                                      static_cast<float>(view.height));
    return std::ranges::none_of(views, [&](const PhBoardView &kept) {
      const float distance = phBoardViewDistance(view, kept);
      if (distance < 0.0f)
        return false; // too little in common to be the same view
      return distance < kNewViewShare * diagonal &&
             phBoardViewShapeDistance(view, kept) < kNewShapeShare * diagonal;
    });
  }

  void start() {
    stop();
    worker = std::jthread([this](std::stop_token stop) { run(stop); });
  }
  void stop() {
    if (worker.joinable()) {
      worker.request_stop();
      worker.join();
    }
    owner->setStreaming(false);
  }

  void run(std::stop_token stop);
  bool solveViews();
};

void PhLensCalibratorResource::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("Lens Calibrator");
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);

  uint64_t seen = 0;
  bool streaming = false;
  PhBoardView previous;
  int64_t stillSinceNs = 0;

  while (!stop.stop_requested()) {
    std::shared_ptr<PhCameraSensor> picture;
    PhCalibrationBoard description;
    bool hasBoard = false;
    bool ranOut = false;
    {
      std::lock_guard lock(mutex);
      ranOut = noteRanOut();
      if (auto *device = camera.get())
        picture = device->find<PhCameraSensor>(sensor);
      if (auto *resource = board.get()) {
        description = resource->getBoard();
        hasBoard = true;
      }
    }
    if (ranOut)
      owner->notifyPropertyChanged("status");
    auto *server = calibrationServer();
    const char *missing = !picture    ? "Choose a camera."
                          : !hasBoard ? "Choose a calibration board."
                          : !server || !server->hasProvider()
                              ? "Nothing here can find a board: enable the "
                                "OpenCV plugin."
                              : nullptr;
    if (missing) {
      report(missing);
      if (streaming) {
        streaming = false;
        owner->setStreaming(false);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      continue;
    }

    const uint64_t count = picture->frameCount();
    if (count == seen) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    seen = count;
    const auto frame = picture->latest();
    const auto image = frame ? phSensorPicture(*frame, {}) : nullptr;
    if (!image)
      continue;

    PhBoardDetection detection = server->detectBoard(*image, description);
    detection.width = image->width();
    detection.height = image->height();
    const PhBoardView view = phBoardViewOf(detection);

    // Still means the same corners, barely moved, for long enough: a board on
    // its way somewhere is blurred and between two good views.
    const int64_t now = PhFrameStamp::now();
    const float moved =
        previous.ids.empty() ? -1.0f : phBoardViewDistance(view, previous);
    if (moved < 0.0f || moved > kStillPixels)
      stillSinceNs = now;
    previous = view;

    bool captured = false;
    bool changed = false;
    std::array<bool, kCoverageColumns * kCoverageRows> coverage;
    {
      std::lock_guard lock(mutex);
      latest = detection;
      if (autoCapture && now - stillSinceNs >= kStillNs &&
          refuse(detection).empty() && isNewView(view)) {
        views.push_back(view);
        captured = true;
      }
      coverage = coverageOf(views);
      changed = setStatus(viewsStatus());
    }
    if (captured)
      owner->notifyPropertyChanged("views");
    else if (changed)
      owner->notifyPropertyChanged("status");

    PhCameraFrame out;
    out.stamp = frame->stamp;
    out.intrinsics = frame->intrinsics;
    out.image = annotated(*image, detection, coverage);
    output->publish(std::move(out));
    if (!streaming) {
      streaming = true;
      owner->setStreaming(true);
    }
  }
  if (streaming)
    owner->setStreaming(false);
}

bool PhLensCalibratorResource::Impl::solveViews() {
  std::vector<PhBoardView> input;
  PhCalibrationBoard description;
  PhIntrinsicsOptions settings;
  {
    std::lock_guard lock(mutex);
    if (views.size() < kFewestViews) {
      say(std::format("Solving needs at least {} views.", kFewestViews));
      return false;
    }
    auto *resource = board.get();
    if (!resource) {
      say("Choose a calibration board.");
      return false;
    }
    input = views;
    description = resource->getBoard();
    settings = options;
  }

  std::vector<PhCalibrationView> known;
  known.reserve(input.size());
  for (const PhBoardView &view : input) {
    PhCalibrationView &out = known.emplace_back();
    for (size_t i = 0; i < view.ids.size(); ++i) {
      if (view.ids[i] < 0 || view.ids[i] >= description.cornerCount())
        continue;
      out.objectPoints.push_back(description.cornerPosition(view.ids[i]));
      out.imagePoints.emplace_back(view.pixels[2 * i], view.pixels[2 * i + 1]);
    }
  }

  auto *server = calibrationServer();
  PhIntrinsicsSolution solution;
  if (server)
    solution = server->solveIntrinsics(known, input.front().width,
                                       input.front().height, settings);
  else
    solution.error = "Nothing here can solve a calibration.";

  std::lock_guard lock(mutex);
  if (!solution.solved) {
    say("Could not solve: " + solution.error);
    return false;
  }
  intrinsics = solution.intrinsics;
  rms = solution.rms;
  viewRms = solution.viewRms;
  note.clear();
  noteUntilNs = 0;
  status = viewsStatus();
  return true;
}

PhLensCalibratorResource::PhLensCalibratorResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->output});
}

PhLensCalibratorResource::~PhLensCalibratorResource() {
  _impl->stop();
  if (_impl->solver.joinable())
    _impl->solver.join();
}

PhSharedRef<PhDeviceResource> PhLensCalibratorResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return PhSharedRef<PhDeviceResource>(_impl->camera.shared());
}

void PhLensCalibratorResource::setCamera(PhSharedRef<PhDeviceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->camera.shared() == camera.shared())
      return;
    _impl->camera.set(camera.shared());
  }
  notifyPropertyChanged("camera");
}

const std::string &PhLensCalibratorResource::getSensor() const {
  return _impl->sensor;
}

void PhLensCalibratorResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sensor == name)
      return;
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhLensCalibratorResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->camera.get();
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

PhSharedRef<PhCalibrationBoardResource>
PhLensCalibratorResource::getBoard() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->board;
}

void PhLensCalibratorResource::setBoard(
    PhSharedRef<PhCalibrationBoardResource> board) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->board.shared() == board.shared())
      return;
    _impl->board = std::move(board);
  }
  notifyPropertyChanged("board");
}

#define PH_CALIBRATOR_FIELD(Type, Getter, Setter, field, name)                 \
  Type PhLensCalibratorResource::Getter() const {                              \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->field;                                                       \
  }                                                                            \
  void PhLensCalibratorResource::Setter(Type value) {                          \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->field == value)                                               \
        return;                                                                \
      _impl->field = value;                                                    \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_CALIBRATOR_FIELD(PhLensModel, getModel, setModel, options.model, "model")
PH_CALIBRATOR_FIELD(bool, getFixPrincipalPoint, setFixPrincipalPoint,
                    options.fixPrincipalPoint, "fixPrincipalPoint")
PH_CALIBRATOR_FIELD(bool, getFixAspectRatio, setFixAspectRatio,
                    options.fixAspectRatio, "fixAspectRatio")
PH_CALIBRATOR_FIELD(bool, getZeroTangent, setZeroTangent, options.zeroTangent,
                    "zeroTangent")
PH_CALIBRATOR_FIELD(bool, getAutoCapture, setAutoCapture, autoCapture,
                    "autoCapture")
PH_CALIBRATOR_FIELD(int, getMinCorners, setMinCorners, minCorners, "minCorners")
PH_CALIBRATOR_FIELD(double, getRms, setRms, rms, "rms")

#undef PH_CALIBRATOR_FIELD

std::vector<PhBoardView> PhLensCalibratorResource::getViews() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->views;
}

void PhLensCalibratorResource::setViews(const std::vector<PhBoardView> &views) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views = views;
    _impl->viewRms.clear();
  }
  notifyPropertyChanged("views");
}

PhCameraIntrinsics PhLensCalibratorResource::getIntrinsics() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->intrinsics;
}

void PhLensCalibratorResource::setIntrinsics(
    const PhCameraIntrinsics &intrinsics) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->intrinsics == intrinsics)
      return;
    _impl->intrinsics = intrinsics;
  }
  notifyPropertyChanged("intrinsics");
}

bool PhLensCalibratorResource::hasSolution() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->intrinsics.isValid();
}

bool PhLensCalibratorResource::capture() {
  bool taken = false;
  {
    std::lock_guard lock(_impl->mutex);
    const std::string why = _impl->refuse(_impl->latest);
    if (why.empty()) {
      _impl->views.push_back(phBoardViewOf(_impl->latest));
      _impl->setStatus(_impl->viewsStatus());
      taken = true;
    } else {
      _impl->say(why);
    }
  }
  notifyPropertyChanged(taken ? "views" : "status");
  return taken;
}

void PhLensCalibratorResource::solve() {
  if (_impl->solving.exchange(true))
    return;
  if (_impl->solver.joinable())
    _impl->solver.join();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->say("Solving...", kNoteUntilCleared);
  }
  notifyPropertyChanged("status");
  // The resource outlives it: the destructor joins.
  _impl->solver = std::jthread([this] {
    PhThread::setCurrentThreadName("Lens Solver");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    _impl->solveViews();
    _impl->solving = false;
    notifyPropertyChanged();
  });
}

bool PhLensCalibratorResource::solveAndWait() {
  if (_impl->solving.exchange(true))
    return false;
  const bool solved = _impl->solveViews();
  _impl->solving = false;
  notifyPropertyChanged();
  return solved;
}

bool PhLensCalibratorResource::isSolving() const { return _impl->solving; }

void PhLensCalibratorResource::removeWorstView() {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->viewRms.size() != _impl->views.size() || _impl->views.empty()) {
      _impl->say("Solve first: that says which view fits worst.");
      notifyPropertyChanged("status");
      return;
    }
    const auto worst =
        std::ranges::max_element(_impl->viewRms) - _impl->viewRms.begin();
    _impl->views.erase(_impl->views.begin() + worst);
    _impl->viewRms.clear();
  }
  notifyPropertyChanged("views");
  solve();
}

void PhLensCalibratorResource::clearViews() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->views.clear();
    _impl->viewRms.clear();
    _impl->intrinsics = {};
    _impl->rms = 0.0;
    _impl->setStatus(_impl->viewsStatus());
  }
  notifyPropertyChanged();
}

PhPoseSolution PhLensCalibratorResource::solveBoardPose(
    const PhCameraIntrinsics &intrinsics) const {
  PhBoardDetection detection;
  PhCalibrationBoard description;
  {
    std::lock_guard lock(_impl->mutex);
    detection = _impl->latest;
    if (auto *resource = _impl->board.get())
      description = resource->getBoard();
  }
  PhPoseSolution solution;
  if (detection.ids.size() < 4) {
    solution.error = "There is no board in view.";
    return solution;
  }
  if (!intrinsics.isValid()) {
    solution.error = "The camera has no intrinsics to look through.";
    return solution;
  }
  PhCalibrationView view;
  for (size_t i = 0; i < detection.ids.size(); ++i) {
    view.objectPoints.push_back(description.cornerPosition(detection.ids[i]));
    view.imagePoints.push_back(detection.pixels[i]);
  }
  auto *server = calibrationServer();
  if (!server) {
    solution.error = "Nothing here can solve a calibration.";
    return solution;
  }
  return server->solvePose(
      intrinsics.resized(detection.width, detection.height), view);
}

std::string PhLensCalibratorResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->note.empty() ? _impl->status : _impl->note;
}

std::string PhLensCalibratorResource::getSolution() const {
  std::lock_guard lock(_impl->mutex);
  const PhCameraIntrinsics &k = _impl->intrinsics;
  if (!k.isValid())
    return {};
  std::string text = std::format(
      "{}x{}  fx {:.2f}  fy {:.2f}  cx {:.2f}  cy {:.2f}\ncoefficients",
      k.width, k.height, k.fx, k.fy, k.cx, k.cy);
  for (const float c : k.coeffs)
    text += std::format(" {:.5f}", c);
  return text;
}

int PhLensCalibratorResource::getViewCount() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->views.size());
}

float PhLensCalibratorResource::getCoverage() const {
  std::lock_guard lock(_impl->mutex);
  const auto cells = coverageOf(_impl->views);
  return static_cast<float>(std::ranges::count(cells, true)) /
         static_cast<float>(cells.size());
}

int PhLensCalibratorResource::getCornersInView() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->latest.ids.size());
}

void PhLensCalibratorResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.setActive(true);
    _impl->latest = {};
  }
  _impl->start();
}

void PhLensCalibratorResource::onDisable() {
  _impl->stop();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.setActive(false);
    _impl->latest = {};
  }
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhLensCalibratorResource>("LensCalibratorResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Lens Calibrator"))
      .property("camera", &PhLensCalibratorResource::getCamera,
                &PhLensCalibratorResource::setCamera)
      .method("getSensorListStr", &PhLensCalibratorResource::getSensorListStr)
      .property(
          "sensor",
          [](const PhLensCalibratorResource &r) { return r.getSensor(); },
          [](PhLensCalibratorResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .property("board", &PhLensCalibratorResource::getBoard,
                &PhLensCalibratorResource::setBoard)
      .property("model", &PhLensCalibratorResource::getModel,
                &PhLensCalibratorResource::setModel)
      .meta(
          PhMeta::Description,
          "How much of the lens to solve for. Radial2 suits most lenses; a "
          "higher order needs the whole picture covered, or it fits the noise "
          "and bends the corners, however low its error.")
      .property("fixPrincipalPoint",
                &PhLensCalibratorResource::getFixPrincipalPoint,
                &PhLensCalibratorResource::setFixPrincipalPoint)
      .meta(PhMeta::Description,
            "Keeps the optical centre in the middle of the picture. For a long "
            "lens, where it cannot be told from a small turn of the camera.")
      .property("fixAspectRatio", &PhLensCalibratorResource::getFixAspectRatio,
                &PhLensCalibratorResource::setFixAspectRatio)
      .meta(PhMeta::Description, "Square pixels: fx and fy are one number.")
      .property("zeroTangent", &PhLensCalibratorResource::getZeroTangent,
                &PhLensCalibratorResource::setZeroTangent)
      .property("autoCapture", &PhLensCalibratorResource::getAutoCapture,
                &PhLensCalibratorResource::setAutoCapture)
      .meta(PhMeta::Description,
            "Takes a view by itself when the board holds still somewhere new.")
      .property("minCorners", &PhLensCalibratorResource::getMinCorners,
                &PhLensCalibratorResource::setMinCorners)
      .meta(PhMeta::Min, 4)
      .property("views", &PhLensCalibratorResource::getViews,
                &PhLensCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .property("intrinsics", &PhLensCalibratorResource::getIntrinsics,
                &PhLensCalibratorResource::setIntrinsics)
      .meta(PhMeta::EditorVisible, false)
      .property("rms", &PhLensCalibratorResource::getRms,
                &PhLensCalibratorResource::setRms)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("status", &PhLensCalibratorResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("solution", &PhLensCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .readonly_property("viewCount", &PhLensCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("coverage", &PhLensCalibratorResource::getCoverage)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "How much of the picture the captured corners have covered. The "
            "edges are where a lens bends most.")
      .readonly_property("cornersInView",
                         &PhLensCalibratorResource::getCornersInView)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("capture", &PhLensCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description, "Counts what is in view now.")
      .method("solve", &PhLensCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::Description,
            "Fits the lens to the views, on its own thread: read status, or "
            "isSolving, for when it is done.")
      .method("solveAndWait", &PhLensCalibratorResource::solveAndWait)
      .meta(PhMeta::Description,
            "The same, returning true once solved. Seconds, with many views.")
      .method("isSolving", &PhLensCalibratorResource::isSolving)
      .meta(PhMeta::ReadOnly, true)
      .method("removeWorstView", &PhLensCalibratorResource::removeWorstView)
      .meta(PhMeta::AssetAction, "Remove Worst View")
      .meta(PhMeta::Description,
            "Drops the view the last solution fitted worst, and solves again.")
      .method("clearViews", &PhLensCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views");
}
