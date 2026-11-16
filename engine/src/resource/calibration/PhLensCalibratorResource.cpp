#include "resource/calibration/PhLensCalibratorResource.hpp"

#include "PhEngine.hpp"
#include "calibration/PhCalibrationServer.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImagePainter.hpp"
#include "cv/PhUndistort.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhCalibrationBoardResource.hpp"
#include "resource/calibration/PhLensResource.hpp"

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
// How long the picture flashes when a view is taken.
constexpr int64_t kFlashNs = 150'000'000;
// How long the board has to stay in one state before the status says so: it
// comes and goes from one picture to the next, and telling rebuilds the panel.
constexpr int64_t kSteadyNs = 300'000'000;

// What the board looks like from here. The frame of the picture says it, in a
// colour you can read from across the room with the board in your hands.
enum class BoardSeen { None, Part, Known, New };

const char *nameOf(BoardSeen seen) {
  switch (seen) {
  case BoardSeen::Part:
    return "Part";
  case BoardSeen::Known:
    return "Known";
  case BoardSeen::New:
    return "New";
  default:
    return "None";
  }
}

std::array<uint8_t, 3> colourOf(BoardSeen seen) {
  switch (seen) {
  case BoardSeen::Part:
    return {255, 170, 0}; // not enough of it
  case BoardSeen::Known:
    return {60, 170, 255}; // fine, but this view is taken
  case BoardSeen::New:
    return {50, 220, 90}; // hold it there
  default:
    return {230, 50, 40}; // nothing
  }
}

PhCalibrationServer *calibrationServer() {
  return PhEngine::getInstance().findSubsystem<PhCalibrationServer>();
}

// Lifts a cell of the frame towards green, so what is still uncovered shows.
void tintCell(const PhImagePainter &painter, int cellX, int cellY) {
  const int left = cellX * painter.width / kCoverageColumns;
  const int right = (cellX + 1) * painter.width / kCoverageColumns;
  const int top = cellY * painter.height / kCoverageRows;
  const int bottom = (cellY + 1) * painter.height / kCoverageRows;
  for (int y = top; y < bottom; ++y)
    for (int x = left; x < right; ++x) {
      uint8_t *p =
          painter.pixels + (static_cast<size_t>(y) * painter.width + x) * 4;
      p[0] = static_cast<uint8_t>(p[0] * 3 / 4);
      p[1] = static_cast<uint8_t>(p[1] * 3 / 4 + 64);
      p[2] = static_cast<uint8_t>(p[2] * 3 / 4);
    }
}

void flash(const PhImagePainter &painter) {
  const size_t bytes = static_cast<size_t>(painter.width) * painter.height * 4;
  for (size_t i = 0; i < bytes; i += 4)
    for (int c = 0; c < 3; ++c)
      painter.pixels[i + c] =
          static_cast<uint8_t>((painter.pixels[i + c] + 255) / 2);
}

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

struct Annotation {
  const PhBoardDetection &detection;
  const std::array<bool, kCoverageColumns * kCoverageRows> &coverage;
  int columns = 1; // of the board's corners
  BoardSeen seen = BoardSeen::None;
  // How far along holding still is, 0 to 1: auto capture fires at 1.
  float held = 0.0f;
  bool flash = false;
};

std::shared_ptr<PhImage> annotated(const PhImage &source,
                                   const Annotation &what) {
  auto image = std::make_shared<PhImage>(source.width(), source.height(),
                                         PhPixelFormat::RGBA8);
  std::memcpy(image->data(), source.data(), image->totalBytes());
  const int width = image->width();
  const int height = image->height();
  const PhImagePainter painter{image->data(), width, height};
  for (int y = 0; y < kCoverageRows; ++y)
    for (int x = 0; x < kCoverageColumns; ++x)
      if (what.coverage[y * kCoverageColumns + x])
        tintCell(painter, x, y);
  if (what.flash)
    flash(painter);

  // A net over the board: what was found is seen at a glance, and its corners
  // hanging together says the ids are right.
  const auto colour = colourOf(what.seen);
  const int thickness = std::max(1, width / 640);
  const auto &ids = what.detection.ids;
  const auto &pixels = what.detection.pixels;
  for (size_t i = 0; i < ids.size(); ++i)
    for (size_t j = i + 1; j < ids.size(); ++j) {
      const int a = std::min(ids[i], ids[j]);
      const int b = std::max(ids[i], ids[j]);
      const bool sameRow = b == a + 1 && a / what.columns == b / what.columns;
      if (sameRow || b == a + what.columns)
        painter.line(pixels[i].x(), pixels[i].y(), pixels[j].x(), pixels[j].y(),
                     thickness, colour);
    }
  const int size = std::max(2, width / 240);
  for (const PhVector2f &pixel : pixels)
    painter.cross(pixel.x(), pixel.y(), size, {255, 255, 255});

  // The frame of the picture, and along its foot how long to hold still.
  const int frame = std::max(2, width / 100);
  painter.rectangle(0, 0, width, frame, colour);
  painter.rectangle(0, height - frame, width, height, colour);
  painter.rectangle(0, 0, frame, height, colour);
  painter.rectangle(width - frame, 0, width, height, colour);
  if (what.held > 0.0f)
    painter.rectangle(
        0, height - frame,
        static_cast<int>(static_cast<float>(width) * std::min(what.held, 1.0f)),
        height, {255, 255, 255});
  return image;
}

} // namespace

struct PhLensCalibratorResource::Impl {
  PhLensCalibratorResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Annotated");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> camera;
  std::string sensor;
  PhRef<PhCalibrationBoardResource> board;
  PhRef<PhLensResource> lens;
  float lensZoom = 0.0f;
  float lensFocus = 0.0f;
  PhIntrinsicsOptions options;
  bool autoCapture = true;
  bool showUndistorted = false;
  int minCorners = 12;
  std::vector<PhBoardView> views;
  PhCameraIntrinsics intrinsics;
  double rms = 0.0;
  std::vector<double> viewRms;
  PhBoardDetection latest;
  // What the status says: the looking state (`status`), or for a while the
  // answer to something asked (`note`).
  std::string status = "Not in use.";
  PhSeverity statusSeverity = PhSeverity::Info;
  std::string note;
  PhSeverity noteSeverity = PhSeverity::Info;
  int64_t noteUntilNs = 0;
  BoardSeen boardSeen = BoardSeen::None;
  int64_t flashUntilNs = 0;

  std::jthread solver;
  std::atomic<bool> solving{false};

  // Called with `mutex` held. A solved lens makes it good news.
  bool setStatus(std::string text) {
    const PhSeverity severity =
        intrinsics.isValid() ? PhSeverity::Ok : PhSeverity::Info;
    if (status == text && statusSeverity == severity)
      return false;
    status = std::move(text);
    statusSeverity = severity;
    return true;
  }
  // What it says now, onto the source's status. Without `mutex`: that tells.
  void publish() {
    PhDiagnostic now;
    {
      std::lock_guard lock(mutex);
      now = note.empty() ? PhDiagnostic{statusSeverity, status, {}}
                         : PhDiagnostic{noteSeverity, note, {}};
    }
    owner->status().report(std::move(now));
  }
  void report(PhDiagnostic diagnostic) {
    {
      std::lock_guard lock(mutex);
      status = std::move(diagnostic.message);
      statusSeverity = diagnostic.severity;
    }
    publish();
  }
  // The answer to something asked for. Called with `mutex` held.
  void say(PhDiagnostic diagnostic, int64_t forNs = kNoteNs) {
    note = std::move(diagnostic.message);
    noteSeverity = diagnostic.severity;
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

  // The status with the board in this state. Called with `mutex` held.
  std::string lookingStatus(BoardSeen state) const {
    switch (state) {
    case BoardSeen::None:
      return "No board in view. " + viewsStatus();
    case BoardSeen::Part:
      return "Only part of the board in view. " + viewsStatus();
    case BoardSeen::Known:
      return "This view is already taken: move or tilt the board. " +
             viewsStatus();
    default:
      return (autoCapture ? "Board in view: hold it still. "
                          : "Board in view: capture when ready. ") +
             viewsStatus();
    }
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
    owner->stopWorker();
    owner->startWorker(
        "Lens Calibrator", [this](std::stop_token stop) { run(stop); },
        PhThread::Priority::Low);
  }
  void stop() {
    owner->stopWorker();
    report(PhDiagnostic::notInUse());
  }

  void run(std::stop_token stop);
  bool solveViews();
};

void PhLensCalibratorResource::Impl::run(std::stop_token stop) {
  uint64_t seen = 0;
  bool streaming = false;
  PhBoardView previous;
  int64_t stillSinceNs = 0;
  BoardSeen steadyCandidate = BoardSeen::None;
  int64_t steadySinceNs = 0;
  BoardSeen reported = BoardSeen::None;
  bool everReported = false;
  PhUndistorter undistorter;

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
      publish();
    auto *server = calibrationServer();
    const char *missing = !picture    ? "Choose a camera."
                          : !hasBoard ? "Choose a calibration board."
                          : !server || !server->hasProvider()
                              ? "Nothing here can find a board: enable the "
                                "OpenCV plugin."
                              : nullptr;
    if (missing) {
      report(hasBoard && picture ? PhDiagnostic::error(missing)
                                 : PhDiagnostic::info(missing));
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
    BoardSeen state = BoardSeen::None;
    float held = 0.0f;
    bool flash = false;
    {
      std::lock_guard lock(mutex);
      latest = detection;
      if (!detection.ids.empty())
        state = !refuse(detection).empty() ? BoardSeen::Part
                : isNewView(view)          ? BoardSeen::New
                                           : BoardSeen::Known;
      if (autoCapture && state == BoardSeen::New) {
        held = static_cast<float>(now - stillSinceNs) /
               static_cast<float>(kStillNs);
        if (held >= 1.0f) {
          views.push_back(view);
          captured = true;
          flashUntilNs = now + kFlashNs;
          state = BoardSeen::Known;
          held = 0.0f;
        }
      }
      boardSeen = state;
      flash = now < flashUntilNs;
      coverage = coverageOf(views);

      if (state != steadyCandidate) {
        steadyCandidate = state;
        steadySinceNs = now;
      }
      if (captured || !everReported ||
          (reported != state && now - steadySinceNs >= kSteadyNs)) {
        reported = state;
        everReported = true;
        changed = setStatus(lookingStatus(state));
      }
    }
    if (captured)
      owner->notifyPropertyChanged("views");
    if (captured || changed)
      publish();

    PhCameraFrame out;
    out.stamp = frame->stamp;
    out.intrinsics = frame->intrinsics;
    PhCameraIntrinsics solved;
    {
      std::lock_guard lock(mutex);
      if (showUndistorted)
        solved = intrinsics;
    }
    if (solved.isValid()) {
      out.image = undistorter.apply(*image, solved, PhUndistortFit::Whole);
      out.intrinsics = undistorter.straightLens();
    } else {
      out.image = annotated(*image, {detection, coverage,
                                     std::max(1, description.pointColumns()),
                                     state, held, flash});
    }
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
      say(PhDiagnostic::info(
          std::format("Solving needs at least {} views.", kFewestViews)));
      return false;
    }
    auto *resource = board.get();
    if (!resource) {
      say(PhDiagnostic::info("Choose a calibration board."));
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
      if (view.ids[i] < 0 || view.ids[i] >= description.pointCount())
        continue;
      out.objectPoints.push_back(description.pointPosition(view.ids[i]));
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
    say(PhDiagnostic::error("Could not solve: " + solution.error));
    return false;
  }
  intrinsics = solution.intrinsics;
  rms = solution.rms;
  viewRms = solution.viewRms;
  note.clear();
  noteUntilNs = 0;
  setStatus(viewsStatus());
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

PhRef<PhSensorSourceResource> PhLensCalibratorResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return PhRef<PhSensorSourceResource>(_impl->camera.shared());
}

void PhLensCalibratorResource::setCamera(PhRef<PhSensorSourceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->camera.shared() == camera.shared())
      return;
    _impl->camera = camera.shared();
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

PhRef<PhCalibrationBoardResource> PhLensCalibratorResource::getBoard() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->board;
}

void PhLensCalibratorResource::setBoard(
    PhRef<PhCalibrationBoardResource> board) {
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

PH_CALIBRATOR_FIELD(float, getLensZoom, setLensZoom, lensZoom, "lensZoom")
PH_CALIBRATOR_FIELD(float, getLensFocus, setLensFocus, lensFocus, "lensFocus")
PH_CALIBRATOR_FIELD(PhLensModel, getModel, setModel, options.model, "model")
PH_CALIBRATOR_FIELD(bool, getFixPrincipalPoint, setFixPrincipalPoint,
                    options.fixPrincipalPoint, "fixPrincipalPoint")
PH_CALIBRATOR_FIELD(bool, getFixAspectRatio, setFixAspectRatio,
                    options.fixAspectRatio, "fixAspectRatio")
PH_CALIBRATOR_FIELD(bool, getZeroTangent, setZeroTangent, options.zeroTangent,
                    "zeroTangent")
PH_CALIBRATOR_FIELD(bool, getAutoCapture, setAutoCapture, autoCapture,
                    "autoCapture")
PH_CALIBRATOR_FIELD(bool, getShowUndistorted, setShowUndistorted,
                    showUndistorted, "showUndistorted")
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

PhRef<PhLensResource> PhLensCalibratorResource::getLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lens;
}

void PhLensCalibratorResource::setLens(PhRef<PhLensResource> lens) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->lens.shared() == lens.shared())
      return;
    _impl->lens = std::move(lens);
  }
  notifyPropertyChanged("lens");
}

bool PhLensCalibratorResource::addToLens() {
  PhRef<PhLensResource> lens;
  PhCameraIntrinsics intrinsics;
  float zoom, focus;
  {
    std::lock_guard lock(_impl->mutex);
    lens = _impl->lens;
    intrinsics = _impl->intrinsics;
    zoom = _impl->lensZoom;
    focus = _impl->lensFocus;
    if (!lens.get()) {
      _impl->say(PhDiagnostic::info("Choose a lens to add this to."));
    } else if (!intrinsics.isValid()) {
      _impl->say(
          PhDiagnostic::info("Solve first: there is nothing to add yet."));
    }
  }
  bool added = false;
  if (lens.get() && intrinsics.isValid()) {
    added = lens->addMeasurement(zoom, focus, intrinsics);
    std::lock_guard lock(_impl->mutex);
    _impl->say(added ? PhDiagnostic::ok(std::format(
                           "Added at zoom {:.3f}, focus {:.3f}. Now set the "
                           "next position and Clear Views.",
                           zoom, focus))
                     : PhDiagnostic::error("The lens uses another distortion "
                                           "model: solve with the same one."));
  }
  _impl->publish();
  return added;
}

bool PhLensCalibratorResource::capture() {
  bool taken = false;
  {
    std::lock_guard lock(_impl->mutex);
    const std::string why = _impl->refuse(_impl->latest);
    if (why.empty()) {
      _impl->views.push_back(phBoardViewOf(_impl->latest));
      _impl->setStatus(_impl->viewsStatus());
      _impl->flashUntilNs = PhFrameStamp::now() + kFlashNs;
      taken = true;
    } else {
      _impl->say(PhDiagnostic::warning(why));
    }
  }
  if (taken)
    notifyPropertyChanged("views");
  _impl->publish();
  return taken;
}

void PhLensCalibratorResource::solve() {
  if (_impl->solving.exchange(true))
    return;
  if (_impl->solver.joinable())
    _impl->solver.join();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->say(PhDiagnostic::info("Solving..."), kNoteUntilCleared);
  }
  _impl->publish();
  // The resource outlives it: the destructor joins.
  _impl->solver = std::jthread([this] {
    PhThread::setCurrentThreadName("Lens Solver");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    _impl->solveViews();
    _impl->solving = false;
    _impl->publish();
    notifyPropertyChanged();
  });
}

bool PhLensCalibratorResource::solveAndWait() {
  if (_impl->solving.exchange(true))
    return false;
  const bool solved = _impl->solveViews();
  _impl->solving = false;
  _impl->publish();
  notifyPropertyChanged();
  return solved;
}

bool PhLensCalibratorResource::isSolving() const { return _impl->solving; }

void PhLensCalibratorResource::removeWorstView() {
  bool removed = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->viewRms.size() != _impl->views.size() || _impl->views.empty()) {
      _impl->say(
          PhDiagnostic::info("Solve first: that says which view fits worst."));
    } else {
      const auto worst =
          std::ranges::max_element(_impl->viewRms) - _impl->viewRms.begin();
      _impl->views.erase(_impl->views.begin() + worst);
      _impl->viewRms.clear();
      removed = true;
    }
  }
  if (!removed) {
    _impl->publish();
    return;
  }
  notifyPropertyChanged("views");
  solve();
}

std::vector<double> PhLensCalibratorResource::getViewErrors() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->viewRms;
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
  _impl->publish();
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
    view.objectPoints.push_back(description.pointPosition(detection.ids[i]));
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

std::string PhLensCalibratorResource::getBoardSeen() const {
  std::lock_guard lock(_impl->mutex);
  return nameOf(_impl->boardSeen);
}

int PhLensCalibratorResource::getCornersInView() const {
  std::lock_guard lock(_impl->mutex);
  return static_cast<int>(_impl->latest.ids.size());
}

void PhLensCalibratorResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->latest = {};
  }
  _impl->start();
}

void PhLensCalibratorResource::onDisable() {
  _impl->stop();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->latest = {};
  }
}

std::vector<PhWorkflowStep> PhLensCalibratorResource::getSteps() const {
  using State = PhWorkflowState;
  const bool setUp = getCamera().get() && getBoard().get();
  const size_t views = static_cast<size_t>(getViewCount());
  const bool solved = hasSolution();
  auto after = [](bool before, bool done) {
    return !before ? State::NotReady : done ? State::Done : State::Ready;
  };
  return {
      {"setup",
       "Camera and Board",
       "The camera to calibrate and the board it will see.",
       setUp ? State::Done : State::Ready,
       {},
       {}},
      {"capture",
       "Capture Views",
       std::format("Move the board about, tilted and into the corners of the "
                   "picture: {} views or more.",
                   kEnoughViews),
       after(setUp, views >= kEnoughViews),
       {},
       {}},
      {"solve",
       "Solve",
       "Fit the lens to the views. Lines in the world should come out straight "
       "with Show Undistorted, out to the corners.",
       after(views >= kFewestViews, solved),
       {},
       {}},
      {"apply",
       "Apply",
       "Give the solution to a camera in a scene, place that camera from the "
       "board in view, or add it to a Lens asset.",
       solved ? State::Ready : State::NotReady,
       "CameraComponent3d",
       {"ApplyLensCalibrationCommand", "PlaceCameraFromBoardCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhLensCalibratorResource>("LensCalibratorResource")
      .type_meta(PhMeta::UsesProviders, "calibration")
      .module("Resource")
      .constructor<>()
      .base_class<PhWorkflowResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Lens Calibrator"))
      .property("camera", &PhLensCalibratorResource::getCamera,
                &PhLensCalibratorResource::setCamera)
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getSensorListStr", &PhLensCalibratorResource::getSensorListStr)
      .property(
          "sensor",
          [](const PhLensCalibratorResource &r) { return r.getSensor(); },
          [](PhLensCalibratorResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("board", &PhLensCalibratorResource::getBoard,
                &PhLensCalibratorResource::setBoard)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::WorkflowStep, "setup")
      .property("lens", &PhLensCalibratorResource::getLens,
                &PhLensCalibratorResource::setLens)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The Lens asset Add To Lens adds this solution to, as what the "
            "lens does at the position below.")
      .meta(PhMeta::WorkflowStep, "apply")
      .property("lensZoom", &PhLensCalibratorResource::getLensZoom,
                &PhLensCalibratorResource::setLensZoom)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Description,
            "Where the zoom ring is for these views, 0 to 1.")
      .meta(PhMeta::WorkflowStep, "apply")
      .property("lensFocus", &PhLensCalibratorResource::getLensFocus,
                &PhLensCalibratorResource::setLensFocus)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Description,
            "Where the focus ring is for these views, 0 to 1.")
      .meta(PhMeta::WorkflowStep, "apply")
      .property("model", &PhLensCalibratorResource::getModel,
                &PhLensCalibratorResource::setModel)
      .meta(
          PhMeta::Description,
          "How much of the lens to solve for. Radial2 suits most lenses; a "
          "higher order needs the whole picture covered, or it fits the noise "
          "and bends the corners, however low its error.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("fixPrincipalPoint",
                &PhLensCalibratorResource::getFixPrincipalPoint,
                &PhLensCalibratorResource::setFixPrincipalPoint)
      .meta(PhMeta::Description,
            "Keeps the optical centre in the middle of the picture. For a long "
            "lens, where it cannot be told from a small turn of the camera.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("fixAspectRatio", &PhLensCalibratorResource::getFixAspectRatio,
                &PhLensCalibratorResource::setFixAspectRatio)
      .meta(PhMeta::Description, "Square pixels: fx and fy are one number.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("zeroTangent", &PhLensCalibratorResource::getZeroTangent,
                &PhLensCalibratorResource::setZeroTangent)
      .meta(PhMeta::WorkflowStep, "solve")
      .property("showUndistorted",
                &PhLensCalibratorResource::getShowUndistorted,
                &PhLensCalibratorResource::setShowUndistorted)
      .meta(PhMeta::Description,
            "Shows the picture with the solved lens taken out. Lines in the "
            "world coming out straight, out to the corners, are how to see "
            "that a solution is good.")
      .meta(PhMeta::WorkflowStep, "solve")
      .property("autoCapture", &PhLensCalibratorResource::getAutoCapture,
                &PhLensCalibratorResource::setAutoCapture)
      .meta(PhMeta::Description,
            "Takes a view by itself when the board holds still somewhere new.")
      .meta(PhMeta::WorkflowStep, "capture")
      .property("minCorners", &PhLensCalibratorResource::getMinCorners,
                &PhLensCalibratorResource::setMinCorners)
      .meta(PhMeta::Min, 4)
      .meta(PhMeta::WorkflowStep, "capture")
      .property("views", &PhLensCalibratorResource::getViews,
                &PhLensCalibratorResource::setViews)
      .meta(PhMeta::EditorVisible, false)
      .property("intrinsics", &PhLensCalibratorResource::getIntrinsics,
                &PhLensCalibratorResource::setIntrinsics)
      .meta(PhMeta::EditorVisible, false)
      .property("rms", &PhLensCalibratorResource::getRms,
                &PhLensCalibratorResource::setRms)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("solution", &PhLensCalibratorResource::getSolution)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "solve")
      .readonly_property("viewCount", &PhLensCalibratorResource::getViewCount)
      .meta(PhMeta::Transient, true)
      .readonly_property("coverage", &PhLensCalibratorResource::getCoverage)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "How much of the picture the captured corners have covered. The "
            "edges are where a lens bends most.")
      .meta(PhMeta::WorkflowStep, "capture")
      .readonly_property("boardSeen", &PhLensCalibratorResource::getBoardSeen)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "What the frame of the Annotated picture says. None: no board. "
            "Part: too little of it. Known: this view is already taken. New: "
            "hold it there.")
      .readonly_property("cornersInView",
                         &PhLensCalibratorResource::getCornersInView)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("capture", &PhLensCalibratorResource::capture)
      .meta(PhMeta::AssetAction, "Capture")
      .meta(PhMeta::Description, "Counts what is in view now.")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("solve", &PhLensCalibratorResource::solve)
      .meta(PhMeta::AssetAction, "Solve")
      .meta(PhMeta::Description,
            "Fits the lens to the views, on its own thread: read status, or "
            "isSolving, for when it is done.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("solveAndWait", &PhLensCalibratorResource::solveAndWait)
      .meta(PhMeta::Description,
            "The same, returning true once solved. Seconds, with many views.")
      .method("isSolving", &PhLensCalibratorResource::isSolving)
      .meta(PhMeta::ReadOnly, true)
      .readonly_property("viewErrors", &PhLensCalibratorResource::getViewErrors)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Each view's error as last solved, in pixels: the one far above "
            "the rest is the one Remove Worst drops.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("removeWorstView", &PhLensCalibratorResource::removeWorstView)
      .meta(PhMeta::AssetAction, "Remove Worst View")
      .meta(PhMeta::Description,
            "Drops the view the last solution fitted worst, and solves again.")
      .meta(PhMeta::WorkflowStep, "solve")
      .method("clearViews", &PhLensCalibratorResource::clearViews)
      .meta(PhMeta::AssetAction, "Clear Views")
      .meta(PhMeta::WorkflowStep, "capture")
      .method("addToLens", &PhLensCalibratorResource::addToLens)
      .meta(PhMeta::AssetAction, "Add To Lens")
      .meta(PhMeta::Description,
            "Adds the solution to the Lens asset, at lensZoom and lensFocus. A "
            "point already there is replaced.")
      .meta(PhMeta::WorkflowStep, "apply");
}
