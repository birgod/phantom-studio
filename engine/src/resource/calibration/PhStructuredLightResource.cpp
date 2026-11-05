#include "PhStructuredLightResource.hpp"
#include "PhImage.hpp"
#include "PhImageOps.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhSensor.hpp"
#include "PhSensors.hpp"
#include "PhTestPatternResource.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <mutex>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

constexpr float kSteadyShare = 0.9f; // of the change, to count as arrived
constexpr float kFewestLevels = 3.0f;
constexpr double kLongestChange = 2.5; // seconds to look for it arriving
constexpr double kLongestWaitForFrame = 2.0;

double secondsSince(Clock::time_point start) {
  return std::chrono::duration<double>(Clock::now() - start).count();
}

float meanOf(const PhImage &gray) {
  const size_t count = static_cast<size_t>(gray.width()) * gray.height();
  double sum = 0.0;
  for (size_t i = 0; i < count; i += 11)
    sum += gray.data()[i];
  return static_cast<float>(sum / static_cast<double>(count / 11 + 1));
}

std::shared_ptr<const PhImage> grayOf(const PhCameraFrame &frame) {
  if (!frame.image)
    return nullptr;
  return frame.image->format() == PhPixelFormat::R8
             ? frame.image
             : std::shared_ptr<const PhImage>(
                   PhImageOps::convert(*frame.image, PhPixelFormat::R8));
}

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
  PhResourceClaim<PhDeviceResource> camera;
  std::string sensor;
  PhSharedRef<PhTestPatternResource> pattern;
  float settle = 0.0f;
  float measuredSettle = 0.0f;
  int framesPerStep = 2;
  float minContrast = 15.0f;
  int window = 4;
  int sampleSpacing = 8;
  bool showMap = true;
  std::string status = "Not in use.";
  std::shared_ptr<const PhGrayCodeMap> map;
  std::shared_ptr<const PhImage> mapPicture;
  std::shared_ptr<const PhImage> white;
  PhProjectionSamples samples;
  std::vector<float> surfacePoints;
  std::atomic<uint64_t> scans{0};

  std::jthread preview;
  std::jthread scanner;
  std::atomic<bool> scanning{false};
  std::atomic<float> progress{0.0f};

  void say(const std::string &text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = text;
    }
    owner->notifyPropertyChanged("status");
  }

  std::shared_ptr<PhCameraSensor> findPicture() {
    std::lock_guard lock(mutex);
    auto *device = camera.get();
    return device ? device->find<PhCameraSensor>(sensor) : nullptr;
  }

  // What the camera sends next, after whatever it has sent already.
  static std::shared_ptr<const PhCameraFrame>
  nextFrame(const std::stop_token &stop, PhCameraSensor &picture,
            uint64_t &seen) {
    const auto start = Clock::now();
    while (!stop.stop_requested() &&
           secondsSince(start) < kLongestWaitForFrame) {
      const uint64_t count = picture.frameCount();
      if (count != seen) {
        seen = count;
        return picture.latest();
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return nullptr;
  }

  // How long a change of picture takes to come back through the camera: from
  // black to white, until the picture stops getting brighter. Negative if it
  // does not change at all, which is the camera looking somewhere else or the
  // pattern not being on the projector.
  float measureSettle(const std::stop_token &stop, PhCameraSensor &picture,
                      PhTestPatternResource &shown) {
    shown.setStep(0);
    std::this_thread::sleep_for(std::chrono::milliseconds(800));
    uint64_t seen = picture.frameCount();
    const auto first = nextFrame(stop, picture, seen);
    const auto dark = first ? grayOf(*first) : nullptr;
    if (!dark)
      return -1.0f;
    const float black = meanOf(*dark);

    shown.setStep(1);
    const auto start = Clock::now();
    std::vector<std::pair<double, float>> means;
    while (!stop.stop_requested() && secondsSince(start) < kLongestChange) {
      const auto frame = nextFrame(stop, picture, seen);
      const auto gray = frame ? grayOf(*frame) : nullptr;
      if (!gray)
        return -1.0f;
      const float mean = meanOf(*gray);
      means.emplace_back(secondsSince(start), mean);
      // Steady for three pictures, and up from where it was.
      if (means.size() >= 4 && mean - black >= kFewestLevels) {
        const float span = mean - black;
        bool steady = true;
        for (size_t i = means.size() - 3; i < means.size(); ++i)
          steady = steady && std::abs(means[i].second - mean) <= 0.01f * span;
        if (steady)
          break;
      }
    }
    if (means.empty() || means.back().second - black < kFewestLevels)
      return -1.0f;
    const float arrived = black + kSteadyShare * (means.back().second - black);
    for (const auto &[seconds, mean] : means)
      if (mean >= arrived)
        return static_cast<float>(seconds) * 1.25f + 0.03f;
    return static_cast<float>(means.back().first) * 1.25f + 0.03f;
  }

  bool runScan(const std::stop_token &stop) {
    PhResourceClaim<PhDeviceResource> holding;
    PhSharedRef<PhTestPatternResource> patternRef;
    int frames;
    float wait;
    PhGrayCodeOptions options;
    int spacing;
    {
      std::lock_guard lock(mutex);
      holding.set(camera.shared());
      patternRef = pattern;
      frames = framesPerStep;
      wait = settle;
      options.minContrast = minContrast;
      options.window = window;
      spacing = sampleSpacing;
    }
    auto *shown = patternRef.get();
    if (!holding.get()) {
      say("Choose a camera.");
      return false;
    }
    if (!shown) {
      say("Choose a Test Pattern, and show it through the projector's output.");
      return false;
    }
    holding.setActive(true);
    const auto picture = findPicture();
    if (!picture) {
      holding.setActive(false);
      say("This camera has no such picture.");
      return false;
    }

    const PhTestPatternKind wasKind = shown->getPattern();
    const int wasStep = shown->getStep();
    const auto putBack = [&] {
      shown->setStep(wasStep);
      shown->setPattern(wasKind);
      holding.setActive(false);
    };
    shown->setPattern(PhTestPatternKind::GrayCode);
    const PhGrayCodeLayout layout = shown->getLayout();
    const int steps = layout.stepCount();

    if (wait <= 0.0f) {
      say("Measuring how long the projector and camera take.");
      wait = measureSettle(stop, *picture, *shown);
      if (stop.stop_requested()) {
        putBack();
        say("Stopped.");
        return false;
      }
      if (wait < 0.0f) {
        putBack();
        say("Showing the pattern changed nothing in the camera's picture. Is "
            "the Test Pattern on the projector's output, and the camera "
            "looking at where it falls?");
        return false;
      }
      {
        std::lock_guard lock(mutex);
        measuredSettle = wait;
      }
      owner->notifyPropertyChanged("measuredSettle");
    }

    std::vector<std::shared_ptr<const PhImage>> pictures;
    pictures.reserve(static_cast<size_t>(steps));
    for (int step = 0; step < steps; ++step) {
      say(std::format("Scanning: {} of {}.", step + 1, steps));
      shown->setStep(step);
      std::this_thread::sleep_for(std::chrono::duration<float>(wait));
      uint64_t seen = picture->frameCount();
      // The picture on its way now may have been started before the change, if
      // anything held things up: one such among forty still reads as a scan, a
      // little wrong. The one after it cannot have been.
      if (!nextFrame(stop, *picture, seen) && !stop.stop_requested()) {
        putBack();
        say("The camera stopped sending pictures.");
        return false;
      }
      std::vector<std::shared_ptr<const PhImage>> taken;
      for (int i = 0; i < frames; ++i) {
        const auto frame = nextFrame(stop, *picture, seen);
        const auto gray = frame ? grayOf(*frame) : nullptr;
        if (!gray)
          break;
        taken.push_back(gray);
      }
      if (stop.stop_requested() || static_cast<int>(taken.size()) != frames) {
        putBack();
        say(stop.stop_requested() ? "Stopped."
                                  : "The camera stopped sending pictures.");
        return false;
      }
      if (taken.size() == 1) {
        pictures.push_back(taken.front());
      } else {
        auto mean = std::make_shared<PhImage>(
            taken.front()->width(), taken.front()->height(), PhPixelFormat::R8);
        const size_t count =
            static_cast<size_t>(mean->width()) * mean->height();
        for (size_t p = 0; p < count; ++p) {
          int sum = 0;
          for (const auto &one : taken)
            sum += one->data()[p];
          mean->data()[p] = static_cast<uint8_t>(
              (sum + static_cast<int>(taken.size()) / 2) / taken.size());
        }
        pictures.push_back(std::move(mean));
      }
      progress = static_cast<float>(step + 1) / static_cast<float>(steps);
      owner->notifyPropertyChanged("progress");
    }
    putBack();

    say("Reading what was seen.");
    auto found = std::make_shared<PhGrayCodeMap>(
        phDecodeGrayCode(layout, pictures, options));
    if (!found->error.empty()) {
      say(std::format("Could not read it: {}.", found->error));
      return false;
    }
    const auto samplesFound = phSampleProjection(*found, layout, spacing);
    const auto colour = pictureOf(*found);
    const float share = 100.0f * static_cast<float>(found->known) /
                        static_cast<float>(found->u.size());
    {
      std::lock_guard lock(mutex);
      map = found;
      mapPicture = colour;
      white = pictures[1];
      samples = samplesFound;
      surfacePoints.clear(); // of the last scan, which this one replaces
    }
    ++scans;
    say(std::format(
        "Read {:.0f}% of the camera's picture. Finest stripes read: {} x {} "
        "projector pixels.",
        share, found->columnStripe, found->rowStripe));
    owner->notifyPropertyChanged("samples");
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

PhSharedRef<PhDeviceResource> PhStructuredLightResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->camera.shared();
}

void PhStructuredLightResource::setCamera(
    PhSharedRef<PhDeviceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.set(camera.shared());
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

PhSharedRef<PhTestPatternResource>
PhStructuredLightResource::getPattern() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->pattern;
}

void PhStructuredLightResource::setPattern(
    PhSharedRef<PhTestPatternResource> pattern) {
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
    _impl->surfacePoints.clear();
  }
  _impl->say("Cleared.");
  notifyPropertyChanged("samples");
}

std::string PhStructuredLightResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

uint64_t PhStructuredLightResource::getScanCount() const {
  return _impl->scans;
}

void PhStructuredLightResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.setActive(true);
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
  _impl->camera.setActive(false);
}

PH_REGISTRATION {
  PhType<PhStructuredLightResource>("StructuredLightResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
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
      .property(
          "sensor",
          [](const PhStructuredLightResource &r) { return r.getSensor(); },
          [](PhStructuredLightResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The camera's picture. Empty is its first.")
      .property("pattern", &PhStructuredLightResource::getPattern,
                &PhStructuredLightResource::setPattern)
      .meta(PhMeta::Description,
            "The Test Pattern shown through the projector's output, which this "
            "goes through by itself.")
      .property("settle", &PhStructuredLightResource::getSettle,
                &PhStructuredLightResource::setSettle)
      .meta(PhMeta::Step, 0.01f)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Seconds to wait after each change of picture, for it to have left "
            "the projector and reached the camera. 0 measures it.")
      .readonly_property("measuredSettle",
                         &PhStructuredLightResource::getMeasuredSettle)
      .meta(PhMeta::Transient, true)
      .property("framesPerStep", &PhStructuredLightResource::getFramesPerStep,
                &PhStructuredLightResource::setFramesPerStep)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 32)
      .meta(PhMeta::Description,
            "Pictures averaged for each step, against the camera's grain.")
      .property("minContrast", &PhStructuredLightResource::getMinContrast,
                &PhStructuredLightResource::setMinContrast)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Description,
            "How many levels white has to be above black for a pixel to "
            "count.")
      .property("window", &PhStructuredLightResource::getWindow,
                &PhStructuredLightResource::setWindow)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 32)
      .meta(PhMeta::Description,
            "Camera pixels each side to fit each answer from. More smooths "
            "more, and loses more around the edges of things.")
      .property("sampleSpacing", &PhStructuredLightResource::getSampleSpacing,
                &PhStructuredLightResource::setSampleSpacing)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 256)
      .meta(PhMeta::Description,
            "How many camera pixels apart what is kept with the project is.")
      .property("showMap", &PhStructuredLightResource::getShowMap,
                &PhStructuredLightResource::setShowMap)
      .meta(PhMeta::Description,
            "Shows what was found, red across and green down, rather than the "
            "camera's picture.")
      .property("samples", &PhStructuredLightResource::getSamples,
                &PhStructuredLightResource::setSamples)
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
      .readonly_property("status", &PhStructuredLightResource::getStatus)
      .meta(PhMeta::Transient, true)
      .method("startScan", &PhStructuredLightResource::startScan)
      .meta(PhMeta::AssetAction, "Scan")
      .meta(PhMeta::Description,
            "Goes through the pattern and reads what the camera sees. Nothing "
            "may move until it is done.")
      .method("scanAndWait", &PhStructuredLightResource::scanAndWait)
      .method("cancelScan", &PhStructuredLightResource::cancelScan)
      .meta(PhMeta::AssetAction, "Stop")
      .method("clearScan", &PhStructuredLightResource::clearScan)
      .meta(PhMeta::AssetAction, "Clear");
}
