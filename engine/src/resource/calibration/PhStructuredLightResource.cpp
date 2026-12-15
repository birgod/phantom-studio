#include "resource/calibration/PhStructuredLightResource.hpp"

#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "device/sensor/PhCameraCapture.hpp"
#include "device/sensor/PhSensor.hpp"
#include "device/sensor/PhSensors.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceClaim.hpp"
#include "resource/calibration/PhTestPatternResource.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>

namespace {

// Across for the column, down for the row, in the colours of a position: dark
// where nothing is known.
std::shared_ptr<PhImage> pictureOf(const PhGrayCodeMap &map) {
  auto image =
      std::make_shared<PhImage>(map.width, map.height, PhPixelFormat::RGBA8);
  image->fill(0, 0, 0, 255);
  uint8_t *out = image->data();
  const float across = 255.0f / std::max(map.projectorWidth - 1, 1);
  const float down = 255.0f / std::max(map.projectorHeight - 1, 1);
  const size_t count = static_cast<size_t>(map.width) * map.height;
  for (size_t i = 0; i < count; ++i)
    if (map.u[i] >= 0.0f) {
      out[i * 4] = static_cast<uint8_t>(map.u[i] * across);
      out[i * 4 + 1] = static_cast<uint8_t>(map.v[i] * down);
      out[i * 4 + 2] = 64;
    }
  return image;
}

} // namespace

struct PhStructuredLightResource::Impl {
  PhStructuredLightResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> output =
      std::make_shared<PhCameraSensor>("Picture");

  mutable std::mutex mutex;
  PhRef<PhSensorSourceResource> camera;
  std::string sensor;
  PhRef<PhTestPatternResource> pattern;
  float settle = 0.0f;
  float measuredSettle = 0.0f;
  int framesPerStep = 2;
  float minContrast = 15.0f;
  int window = 4;
  int sampleSpacing = 8;
  bool showMap = true;
  std::shared_ptr<const PhGrayCodeMap> map;
  std::shared_ptr<const PhImage> mapPicture;
  std::shared_ptr<const PhImage> white;
  PhProjectionSamples samples;
  std::vector<std::shared_ptr<PhSensorSourceResource>> others;
  std::vector<PhProjectionSamples> otherSamples;
  std::vector<float> surfacePoints;
  std::string scanCamera;
  bool scanSolvesLens = false;
  PhWarpScanFit warpFit = PhWarpScanFit::CameraView;
  PhVector4f warpRegion = PhVector4f::Zero();
  std::atomic<uint64_t> scans{0};

  std::jthread preview;
  std::jthread scanner;
  std::atomic<bool> scanning{false};
  std::atomic<float> progress{0.0f};

  void say(PhDiagnostic diagnostic) {
    owner->status().report(std::move(diagnostic));
  }

  std::shared_ptr<PhCameraSensor> findPicture() {
    std::lock_guard lock(mutex);
    auto *device = camera.get();
    return device ? device->find<PhCameraSensor>(sensor) : nullptr;
  }

  // One camera watching the scan, and what it took.
  struct Watcher {
    PhResourceClaim<PhSensorSourceResource> holding;
    std::shared_ptr<PhCameraSensor> picture;
    std::vector<std::shared_ptr<const PhImage>> pictures;
  };

  bool runScan(const std::stop_token &stop) {
    std::vector<Watcher> watchers(1);
    PhRef<PhTestPatternResource> patternRef;
    int frames;
    float wait;
    PhGrayCodeOptions options;
    int spacing;
    std::vector<std::shared_ptr<PhSensorSourceResource>> more;
    {
      std::lock_guard lock(mutex);
      watchers[0].holding.set(camera.shared());
      more = others;
      patternRef = pattern;
      frames = framesPerStep;
      wait = settle;
      options.minContrast = minContrast;
      options.window = window;
      spacing = sampleSpacing;
    }
    for (auto &device : more) {
      watchers.emplace_back();
      watchers.back().holding.set(device);
    }
    auto *shown = patternRef.get();
    if (!watchers[0].holding.get()) {
      say(PhDiagnostic::info("Choose a camera."));
      return false;
    }
    for (size_t c = 1; c < watchers.size(); ++c)
      if (!watchers[c].holding.get()) {
        say(PhDiagnostic::warning(std::format(
            "Other camera {} is empty: choose one, or take it out.", c)));
        return false;
      }
    if (!shown) {
      say(PhDiagnostic::info("Choose a Test Pattern, and show it through the "
                             "projector's output."));
      return false;
    }
    for (Watcher &watcher : watchers)
      watcher.holding.setActive(true);
    const auto letGo = [&] {
      for (Watcher &watcher : watchers)
        watcher.holding.setActive(false);
    };
    watchers[0].picture = findPicture();
    for (size_t c = 1; c < watchers.size(); ++c)
      watchers[c].picture = watchers[c].holding.get()->find<PhCameraSensor>("");
    for (size_t c = 0; c < watchers.size(); ++c)
      if (!watchers[c].picture) {
        letGo();
        say(PhDiagnostic::error(
            c == 0 ? std::string("This camera has no such picture.")
                   : std::format("Other camera {} has no picture.", c)));
        return false;
      }

    const PhTestPatternKind wasKind = shown->getPattern();
    const int wasStep = shown->getStep();
    const auto putBack = [&] {
      shown->setStep(wasStep);
      shown->setPattern(wasKind);
      letGo();
    };
    shown->setPattern(PhTestPatternKind::GrayCode);
    const PhGrayCodeLayout layout = shown->getLayout();
    const int steps = layout.stepCount();

    if (wait <= 0.0f) {
      say(PhDiagnostic::info(
          "Measuring how long the projector and camera take."));
      // The slowest camera's: every one has to have caught up.
      for (size_t c = 0; c < watchers.size() && wait >= 0.0f; ++c) {
        const float taken =
            phMeasureCameraSettle(stop, *watchers[c].picture, [&](bool light) {
              shown->setStep(light ? 1 : 0);
            });
        wait = taken < 0.0f ? -1.0f : std::max(wait, taken);
        if (taken < 0.0f && c > 0 && !stop.stop_requested()) {
          putBack();
          say(PhDiagnostic::error(
              std::format("Showing the pattern changed nothing in other camera "
                          "{}'s picture. Is it looking at where it falls?",
                          c)));
          return false;
        }
      }
      if (stop.stop_requested()) {
        putBack();
        say(PhDiagnostic::info("Stopped."));
        return false;
      }
      if (wait < 0.0f) {
        putBack();
        say(PhDiagnostic::error(
            "Showing the pattern changed nothing in the camera's picture. Is "
            "the Test Pattern on the projector's output, and the camera "
            "looking at where it falls?"));
        return false;
      }
      {
        std::lock_guard lock(mutex);
        measuredSettle = wait;
      }
      owner->notifyPropertyChanged("measuredSettle");
    }

    for (Watcher &watcher : watchers)
      watcher.pictures.reserve(static_cast<size_t>(steps));
    for (int step = 0; step < steps; ++step) {
      say(PhDiagnostic::info(
          std::format("Scanning: {} of {}.", step + 1, steps)));
      shown->setStep(step);
      std::this_thread::sleep_for(std::chrono::duration<float>(wait));
      for (Watcher &watcher : watchers) {
        const auto taken = phAverageCameraFrames(stop, *watcher.picture, frames,
                                                 PhPixelFormat::R8);
        if (!taken) {
          putBack();
          say(stop.stop_requested()
                  ? PhDiagnostic::info("Stopped.")
                  : PhDiagnostic::error(
                        "The camera stopped sending pictures."));
          return false;
        }
        watcher.pictures.push_back(taken);
      }
      progress = static_cast<float>(step + 1) / static_cast<float>(steps);
      owner->notifyPropertyChanged("progress");
    }
    putBack();

    say(PhDiagnostic::info("Reading what was seen."));
    auto found = std::make_shared<PhGrayCodeMap>(
        phDecodeGrayCode(layout, watchers[0].pictures, options));
    if (!found->error.empty()) {
      say(PhDiagnostic::error(
          std::format("Could not read it: {}.", found->error)));
      return false;
    }
    // What the others saw, each in its own pictures. One that read nothing is
    // kept empty and said; the scan of the first still stands.
    std::vector<PhProjectionSamples> moreFound;
    std::string othersSaid;
    for (size_t c = 1; c < watchers.size(); ++c) {
      const PhGrayCodeMap map =
          phDecodeGrayCode(layout, watchers[c].pictures, options);
      if (!map.error.empty()) {
        moreFound.emplace_back();
        othersSaid +=
            std::format(" Other camera {} read nothing: {}.", c, map.error);
        continue;
      }
      moreFound.push_back(phSampleProjection(map, layout, spacing));
      othersSaid += std::format(" Other camera {} read {:.0f}%.", c,
                                100.0f * static_cast<float>(map.known) /
                                    static_cast<float>(map.u.size()));
    }
    const auto samplesFound = phSampleProjection(*found, layout, spacing);
    const auto colour = pictureOf(*found);
    const float share = 100.0f * static_cast<float>(found->known) /
                        static_cast<float>(found->u.size());
    {
      std::lock_guard lock(mutex);
      map = found;
      mapPicture = colour;
      white = watchers[0].pictures[1];
      samples = samplesFound;
      otherSamples = std::move(moreFound);
      surfacePoints.clear(); // of the last scan, which this one replaces
    }
    ++scans;
    say(PhDiagnostic::error(std::format(
        "Read {:.0f}% of the camera's picture. Finest stripes read: {} x {} "
        "projector pixels.{}",
        share, found->columnStripe, found->rowStripe, othersSaid)));
    owner->notifyPropertyChanged("samples");
    owner->notifyPropertyChanged("otherSamples");
    return true;
  }

  void runPreview(std::stop_token stop) {
    PhThread::setCurrentThreadName("Structured Light");
    PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
    uint64_t seen = 0;
    while (!stop.stop_requested()) {
      const auto picture = findPicture();
      if (!picture) {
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
      if (!frame || !frame->image)
        continue;
      PhCameraFrame out;
      out.stamp = frame->stamp;
      out.intrinsics = frame->intrinsics;
      {
        std::lock_guard lock(mutex);
        if (showMap && mapPicture && !scanning)
          out.image = std::const_pointer_cast<PhImage>(mapPicture);
      }
      if (!out.image) {
        const auto rgba = phSensorPicture(*frame, {});
        if (!rgba)
          continue;
        out.image = std::const_pointer_cast<PhImage>(rgba);
      }
      output->publish(std::move(out));
      owner->setStreaming(true);
    }
    owner->setStreaming(false);
  }
};

PhStructuredLightResource::PhStructuredLightResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->output});
}

PhStructuredLightResource::~PhStructuredLightResource() {
  cancelScan();
  if (_impl->scanner.joinable())
    _impl->scanner.join();
  if (_impl->preview.joinable()) {
    _impl->preview.request_stop();
    _impl->preview.join();
  }
}

PhRef<PhSensorSourceResource> PhStructuredLightResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->camera.shared();
}

void PhStructuredLightResource::setCamera(
    PhRef<PhSensorSourceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera = camera.shared();
  }
  notifyPropertyChanged("camera");
}

const std::string &PhStructuredLightResource::getSensor() const {
  return _impl->sensor;
}

void PhStructuredLightResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}

std::string PhStructuredLightResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->camera.get();
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

PhRef<PhTestPatternResource> PhStructuredLightResource::getPattern() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pattern;
}

void PhStructuredLightResource::setPattern(
    PhRef<PhTestPatternResource> pattern) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->pattern = std::move(pattern);
  }
  notifyPropertyChanged("pattern");
}

#define PH_SCAN_FIELD(Type, Getter, Setter, member, name, limit)               \
  Type PhStructuredLightResource::Getter() const {                             \
    std::lock_guard lock(_impl->mutex);                                        \
    return _impl->member;                                                      \
  }                                                                            \
  void PhStructuredLightResource::Setter(Type value) {                         \
    value = limit;                                                             \
    {                                                                          \
      std::lock_guard lock(_impl->mutex);                                      \
      if (_impl->member == value)                                              \
        return;                                                                \
      _impl->member = value;                                                   \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_SCAN_FIELD(float, getSettle, setSettle, settle, "settle",
              std::max(value, 0.0f))
PH_SCAN_FIELD(int, getFramesPerStep, setFramesPerStep, framesPerStep,
              "framesPerStep", std::clamp(value, 1, 32))
PH_SCAN_FIELD(float, getMinContrast, setMinContrast, minContrast, "minContrast",
              std::max(value, 1.0f))
PH_SCAN_FIELD(int, getWindow, setWindow, window, "window",
              std::clamp(value, 1, 32))
PH_SCAN_FIELD(int, getSampleSpacing, setSampleSpacing, sampleSpacing,
              "sampleSpacing", std::clamp(value, 1, 256))
PH_SCAN_FIELD(bool, getShowMap, setShowMap, showMap, "showMap", value)

#undef PH_SCAN_FIELD

float PhStructuredLightResource::getMeasuredSettle() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->measuredSettle;
}

bool PhStructuredLightResource::scan(std::function<void(bool)> done) {
  if (_impl->scanning.exchange(true))
    return false;
  if (_impl->scanner.joinable())
    _impl->scanner.join();
  _impl->progress = 0.0f;
  _impl->scanner = std::jthread(
      [impl = _impl.get(), done = std::move(done)](std::stop_token stop) {
        PhThread::setCurrentThreadName("Scanning");
        const bool worked = impl->runScan(stop);
        if (done)
          done(worked);
        impl->scanning = false;
      });
  return true;
}

bool PhStructuredLightResource::scanAndWait() {
  const uint64_t before = _impl->scans;
  if (!scan())
    return false;
  _impl->scanner.join();
  return _impl->scans != before;
}

void PhStructuredLightResource::cancelScan() { _impl->scanner.request_stop(); }

bool PhStructuredLightResource::isScanning() const { return _impl->scanning; }

float PhStructuredLightResource::getProgress() const { return _impl->progress; }

std::shared_ptr<const PhGrayCodeMap> PhStructuredLightResource::getMap() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->map;
}

std::shared_ptr<const PhImage>
PhStructuredLightResource::getWhiteFrame() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->white;
}

PhProjectionSamples PhStructuredLightResource::getSamples() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->samples;
}

void PhStructuredLightResource::setSamples(const PhProjectionSamples &samples) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->samples = samples;
  }
  notifyPropertyChanged("samples");
}

std::vector<std::shared_ptr<PhSensorSourceResource>>
PhStructuredLightResource::getOtherCameras() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->others;
}

void PhStructuredLightResource::setOtherCameras(
    const std::vector<std::shared_ptr<PhSensorSourceResource>> &cameras) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->others = cameras;
  }
  notifyPropertyChanged("otherCameras");
}

std::vector<PhProjectionSamples>
PhStructuredLightResource::getOtherSamples() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->otherSamples;
}

void PhStructuredLightResource::setOtherSamples(
    const std::vector<PhProjectionSamples> &samples) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->otherSamples = samples;
  }
  notifyPropertyChanged("otherSamples");
}

PhProjectionSamples PhStructuredLightResource::getSamplesOf(int camera) const {
  std::lock_guard lock(_impl->mutex);
  if (camera == 0)
    return _impl->samples;
  if (camera < 0 || static_cast<size_t>(camera) > _impl->otherSamples.size())
    return {};
  return _impl->otherSamples[static_cast<size_t>(camera) - 1];
}

std::vector<float> PhStructuredLightResource::getSurfacePoints() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->surfacePoints;
}

void PhStructuredLightResource::setSurfacePoints(
    const std::vector<float> &points) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->surfacePoints = points;
  }
  notifyPropertyChanged("surfacePoints");
}

void PhStructuredLightResource::clearScan() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->map.reset();
    _impl->mapPicture.reset();
    _impl->white.reset();
    _impl->samples = {};
    _impl->otherSamples.clear();
    _impl->surfacePoints.clear();
  }
  _impl->say(PhDiagnostic::info("Cleared."));
  notifyPropertyChanged("samples");
}

uint64_t PhStructuredLightResource::getScanCount() const {
  return _impl->scans;
}

void PhStructuredLightResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
  }
  _impl->preview = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->runPreview(stop); });
}

void PhStructuredLightResource::onDisable() {
  if (_impl->preview.joinable()) {
    _impl->preview.request_stop();
    _impl->preview.join();
  }
  std::lock_guard lock(_impl->mutex);
}

std::string PhStructuredLightResource::getScanCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scanCamera;
}

void PhStructuredLightResource::setScanCamera(const std::string &nodeId) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->scanCamera == nodeId)
      return;
    _impl->scanCamera = nodeId;
  }
  notifyPropertyChanged("scanCamera");
}

bool PhStructuredLightResource::getScanSolvesLens() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->scanSolvesLens;
}

void PhStructuredLightResource::setScanSolvesLens(bool solves) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->scanSolvesLens == solves)
      return;
    _impl->scanSolvesLens = solves;
  }
  notifyPropertyChanged("scanSolvesLens");
}

PhWarpScanFit PhStructuredLightResource::getWarpFit() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->warpFit;
}

void PhStructuredLightResource::setWarpFit(PhWarpScanFit fit) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->warpFit == fit)
      return;
    _impl->warpFit = fit;
  }
  notifyPropertyChanged("warpFit");
}

PhVector4f PhStructuredLightResource::getWarpRegion() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->warpRegion;
}

void PhStructuredLightResource::setWarpRegion(const PhVector4f &region) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->warpRegion = region;
  }
  notifyPropertyChanged("warpRegion");
}

std::vector<PhProcedureStep> PhStructuredLightResource::getSteps() const {
  const bool setUp = getCamera().get() && getPattern().get();
  const bool scanned = getSamples().isValid();
  const bool located = !getScanCamera().empty();
  return {
      {"setup",
       "Camera and Pattern",
       "The camera, its exposure fixed, and the Test Pattern the projector "
       "shows.",
       phProcedureState(true, setUp),
       {},
       {}},
      {"scan",
       "Scan",
       "Shows the Gray code and reads the camera after each picture. Nothing "
       "may move until it is done.",
       phProcedureState(setUp, scanned),
       {},
       {}},
      {"warp",
       "Fit a Warp",
       "Fits a warp so the picture looks right from where the camera was, or "
       "lies on the model (ModelUv, after Bake Scan To UV).",
       phProcedureState(scanned, false),
       "WarpLayerComponent",
       {"FitWarpToScanCommand"}},
      {"camera",
       "Camera in the Scene",
       "For placing the projector by the room's model: the node standing "
       "where the camera stood.",
       phProcedureState(scanned, located),
       "CameraComponent3d "
       "PanoramicCameraComponent3d",
       {"SetScanCameraCommand"}},
      {"projector",
       "Place the Projector",
       "Puts a projector where the model and the scan agree it is, or keeps "
       "which place on the model's texture each projector pixel lights.",
       phProcedureState(scanned && located, false),
       "ProjectorComponent3d",
       {"PlaceProjectorFromScanCommand", "BakeScanToUvCommand"}},
  };
}

PH_REGISTRATION {
  PhEnum<PhWarpScanFit>("WarpScanFit")
      .module("Resource")
      .value("CameraView", PhWarpScanFit::CameraView)
      .value("ModelUv", PhWarpScanFit::ModelUv);

  PhType<PhStructuredLightResource>("StructuredLightResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcedureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "scan")
      .type_meta(PhMeta::AssetPreview, "media")
      .type_meta("label", std::string("Structured Light"))
      .method("getSensorListStr", &PhStructuredLightResource::getSensorListStr)
      .property("camera", &PhStructuredLightResource::getCamera,
                &PhStructuredLightResource::setCamera)
      .meta(PhMeta::Description,
            "The camera that sees what the projector lights. Fix its exposure "
            "first.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property(
          "sensor",
          [](const PhStructuredLightResource &r) { return r.getSensor(); },
          [](PhStructuredLightResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The camera's picture. Empty is its first.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("otherCameras", &PhStructuredLightResource::getOtherCameras,
                &PhStructuredLightResource::setOtherCameras)
      .meta(PhMeta::RefElement, "SensorSourceResource")
      .meta(PhMeta::Description,
            "More cameras that watch the same scan, each reading what it sees "
            "of the projector at once. Two cameras that saw the same projector "
            "pixels see the same places: a Camera Pair Calibrator relates them "
            "from that, with no board.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("pattern", &PhStructuredLightResource::getPattern,
                &PhStructuredLightResource::setPattern)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The Test Pattern shown through the projector's output, which this "
            "goes through by itself.")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("settle", &PhStructuredLightResource::getSettle,
                &PhStructuredLightResource::setSettle)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds to wait after each change of picture, for it to have left "
            "the projector and reached the camera. 0 measures it.")
      .meta(PhMeta::ProcedureStep, "scan")
      .readonly_property("measuredSettle",
                         &PhStructuredLightResource::getMeasuredSettle)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "scan")
      .property("framesPerStep", &PhStructuredLightResource::getFramesPerStep,
                &PhStructuredLightResource::setFramesPerStep)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 32)
      .meta(PhMeta::Description,
            "Pictures averaged for each step, against the camera's grain.")
      .meta(PhMeta::ProcedureStep, "scan")
      .property("minContrast", &PhStructuredLightResource::getMinContrast,
                &PhStructuredLightResource::setMinContrast)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Description,
            "How many levels white has to be above black for a pixel to "
            "count.")
      .meta(PhMeta::ProcedureStep, "scan")
      .property("window", &PhStructuredLightResource::getWindow,
                &PhStructuredLightResource::setWindow)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 32)
      .meta(PhMeta::Description,
            "Camera pixels each side to fit each answer from. More smooths "
            "more, and loses more around the edges of things.")
      .meta(PhMeta::ProcedureStep, "scan")
      .property("sampleSpacing", &PhStructuredLightResource::getSampleSpacing,
                &PhStructuredLightResource::setSampleSpacing)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description,
            "How many camera pixels apart what is kept with the project is.")
      .meta(PhMeta::ProcedureStep, "scan")
      .property("showMap", &PhStructuredLightResource::getShowMap,
                &PhStructuredLightResource::setShowMap)
      .meta(PhMeta::Description,
            "Shows what was found, red across and green down, rather than the "
            "camera's picture.")
      .meta(PhMeta::ProcedureStep, "scan")
      .property("samples", &PhStructuredLightResource::getSamples,
                &PhStructuredLightResource::setSamples)
      .meta(PhMeta::EditorVisible, false)
      .property("otherSamples", &PhStructuredLightResource::getOtherSamples,
                &PhStructuredLightResource::setOtherSamples)
      .meta(PhMeta::EditorVisible, false)
      .property("surfacePoints", &PhStructuredLightResource::getSurfacePoints,
                &PhStructuredLightResource::setSurfacePoints)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("isScanning", &PhStructuredLightResource::isScanning)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .readonly_property("progress", &PhStructuredLightResource::getProgress)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::EditorVisible, false)
      .method("startScan", &PhStructuredLightResource::startScan)
      .meta(PhMeta::AssetAction, "Scan")
      .meta(PhMeta::Description,
            "Goes through the pattern and reads what the camera sees. Nothing "
            "may move until it is done.")
      .meta(PhMeta::ProcedureStep, "scan")
      .method("scanAndWait", &PhStructuredLightResource::scanAndWait)
      .method("cancelScan", &PhStructuredLightResource::cancelScan)
      .meta(PhMeta::AssetAction, "Stop")
      .meta(PhMeta::ProcedureStep, "scan")
      .method("clearScan", &PhStructuredLightResource::clearScan)
      .meta(PhMeta::AssetAction, "Clear")
      .meta(PhMeta::ProcedureStep, "scan")
      .property("scanSolvesLens", &PhStructuredLightResource::getScanSolvesLens,
                &PhStructuredLightResource::setScanSolvesLens)
      .meta(PhMeta::Description,
            "Place From Scan works out the lens too. Needs a model with depth: "
            "on one flat wall a lens cannot be told from a distance.")
      .meta(PhMeta::ProcedureStep, "projector")
      .property("warpFit", &PhStructuredLightResource::getWarpFit,
                &PhStructuredLightResource::setWarpFit)
      .meta(PhMeta::Description,
            "CameraView: right from where the camera was. ModelUv: the picture "
            "lies on the model by its texture coordinates, right from "
            "anywhere: Bake Scan To UV first.")
      .meta(PhMeta::ProcedureStep, "warp")
      .property("warpRegion", &PhStructuredLightResource::getWarpRegion,
                &PhStructuredLightResource::setWarpRegion)
      .meta(PhMeta::Description,
            "Which part of the camera's picture the warped picture should "
            "fill: x, y, width, height in its pixels. Empty is all that the "
            "scan found.")
      .meta(PhMeta::ProcedureStep, "warp")
      .property("scanCamera", &PhStructuredLightResource::getScanCamera,
                &PhStructuredLightResource::setScanCamera)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The id of the node standing where the camera stood in the scene: "
            "set by the Camera in the Scene step.");
}
