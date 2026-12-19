#include "resource/calibration/PhTrackingDelayResource.hpp"

#include "calibration/PhDelayMeasure.hpp"
#include "core/PhFrameStamp.hpp"
#include "core/PhLease.hpp"
#include "device/sensor/PhSensors.hpp"
#include "media/PhMediaPlayback.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "video/PhVideoFrame.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <mutex>
#include <thread>
#include <vector>

struct PhTrackingDelayResource::Impl {
  PhTrackingDelayResource *owner = nullptr;
  mutable std::mutex mutex;
  PhRef<PhResource> picture;
  std::string pictureSensor;
  PhRef<PhSensorSourceResource> tracker;
  std::string poseSensor;
  std::string lensSensor;
  float seconds = 12.0f;
  float longest = 0.5f;
  std::jthread worker;
  std::atomic<bool> measuring{false};
  bool hasPose = false;
  double poseDelay = 0.0;
  double poseMatch = 0.0;
  bool hasLens = false;
  double lensDelay = 0.0;
  double lensMatch = 0.0;

  void say(PhDiagnostic diagnostic) {
    owner->statusReporter().report(std::move(diagnostic));
  }

  void listen(std::stop_token stop) {
    PhThread::setCurrentThreadName("Delay Meter");
    PhRef<PhResource> source;
    std::string sensorName, poseName, lensName;
    PhRef<PhSensorSourceResource> device;
    double listenFor, longestDelay;
    {
      std::lock_guard lock(mutex);
      source = picture;
      sensorName = pictureSensor;
      device = tracker;
      poseName = poseSensor;
      lensName = lensSensor;
      listenFor = seconds;
      longestDelay = longest;
    }
    if (source.get() == nullptr) {
      say(PhDiagnostic::info("Choose the camera's picture."));
      measuring = false;
      return;
    }
    if (!device.get()) {
      say(PhDiagnostic::info("Choose the tracker."));
      measuring = false;
      return;
    }

    PhMediaPlayback playback;
    playback.setAutoPlay(true);
    playback.setSource(source);
    playback.setSensor(sensorName);
    playback.setActive(true);
    PhLease use(device.shared());

    PhPictureMotionMeter meter;
    std::vector<PhPictureStep> steps;
    std::vector<PhTurnSample> turns;
    std::vector<PhRingSample> rings;
    uint64_t posesSeen = 0;
    uint64_t ringsSeen = 0;
    uint64_t framesSeen = 0;
    const int64_t startNs = PhFrameStamp::now();
    const int64_t untilNs = startNs + static_cast<int64_t>(listenFor * 1e9);
    int64_t saidNs = 0;
    while (!stop.stop_requested() && PhFrameStamp::now() < untilNs) {
      const PhVideoFrame frame = playback.acquire();
      const uint64_t count = playback.frameCount();
      if (count != framesSeen && frame.isValid() && frame.image) {
        framesSeen = count;
        const int64_t timeNs =
            frame.captureTimeNs ? frame.captureTimeNs : PhFrameStamp::now();
        PhPictureStep step;
        if (meter.add(*frame.image, timeNs, step))
          steps.push_back(step);
      }
      if (auto pose = device->find<PhPoseSensor>(poseName)) {
        for (const auto &sample : pose->since(posesSeen))
          turns.push_back({sample->stamp.hostTimeNs, sample->rotation});
        posesSeen = pose->frameCount();
      }
      if (auto lens = device->find<PhLensEncoderSensor>(lensName)) {
        for (const auto &sample : lens->since(ringsSeen))
          rings.push_back({sample->stamp.hostTimeNs, sample->zoom});
        ringsSeen = lens->frameCount();
      }
      const int64_t nowNs = PhFrameStamp::now();
      if (nowNs - saidNs > 500'000'000) {
        saidNs = nowNs;
        say(PhDiagnostic::info(
            std::format("Listening, {:.0f} s to go: {} pictures, {} tracker "
                        "readings. Keep moving, unevenly.",
                        static_cast<double>(untilNs - nowNs) * 1e-9,
                        steps.size(), turns.size() + rings.size())));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    playback.setActive(false);
    use.reset();
    if (stop.stop_requested()) {
      say(PhDiagnostic::info("Cancelled."));
      measuring = false;
      return;
    }

    const auto byTime = [](const auto &a, const auto &b) {
      return a.timeNs < b.timeNs;
    };
    std::sort(turns.begin(), turns.end(), byTime);
    std::sort(rings.begin(), rings.end(), byTime);
    const double shortest = -std::min(longestDelay, 0.2);
    const PhDelaySolution pose =
        phMeasurePoseDelay(steps, turns, shortest, longestDelay);
    const PhDelaySolution lens =
        phMeasureLensDelay(steps, rings, shortest, longestDelay);

    const auto describe = [](const char *what,
                             const PhDelaySolution &solution) {
      if (!solution.solved)
        return std::format("{}: {}.", what, solution.error);
      if (solution.seconds < -0.001)
        return std::format("{}: the picture comes {:.1f} ms ahead of it: no "
                           "delay makes that up, so the picture would have to "
                           "be held back (agreement {:.2f}).",
                           what, -solution.seconds * 1e3, solution.match);
      return std::format("{}: {:.1f} ms (agreement {:.2f}).", what,
                         solution.seconds * 1e3, solution.match);
    };
    {
      std::lock_guard lock(mutex);
      hasPose = pose.solved;
      poseDelay = pose.seconds;
      poseMatch = pose.match;
      hasLens = lens.solved;
      lensDelay = lens.seconds;
      lensMatch = lens.match;
    }
    say(PhDiagnostic{
        pose.solved || lens.solved ? PhSeverity::Ok : PhSeverity::Warning,
        describe("Pan and tilt", pose) + "\n" + describe("Zoom", lens),
        {}});
    measuring = false;
    owner->notifyPropertyChanged("poseDelay");
    owner->notifyPropertyChanged("lensDelay");
  }
};

PhTrackingDelayResource::PhTrackingDelayResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  statusReporter().info("Press Measure, then pan, tilt and zoom unevenly.");
}

PhTrackingDelayResource::~PhTrackingDelayResource() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

PhRef<PhResource> PhTrackingDelayResource::picture() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->picture;
}
void PhTrackingDelayResource::setPicture(PhRef<PhResource> picture) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->picture = std::move(picture);
  }
  notifyPropertyChanged("picture");
}
const std::string &PhTrackingDelayResource::pictureSensor() const {
  return _impl->pictureSensor;
}
void PhTrackingDelayResource::setPictureSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->pictureSensor = name;
  }
  notifyPropertyChanged("pictureSensor");
}
std::string PhTrackingDelayResource::pictureOptions() const {
  return PhMediaPlayback::sourceOptions();
}
std::string PhTrackingDelayResource::pictureSensorOptions() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = dynamic_cast<PhSensorSourceResource *>(_impl->picture.get());
  return device ? device->sensorOptionsOf(PhCameraFrame::kKind) : std::string();
}

PhRef<PhSensorSourceResource> PhTrackingDelayResource::tracker() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->tracker;
}
void PhTrackingDelayResource::setTracker(
    PhRef<PhSensorSourceResource> tracker) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->tracker = std::move(tracker);
  }
  notifyPropertyChanged("tracker");
}
const std::string &PhTrackingDelayResource::poseSensor() const {
  return _impl->poseSensor;
}
void PhTrackingDelayResource::setPoseSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->poseSensor = name;
  }
  notifyPropertyChanged("poseSensor");
}
std::string PhTrackingDelayResource::poseSensorOptions() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->tracker.get();
  return device ? device->sensorOptionsOf(PhPoseFrame::kKind) : std::string();
}
const std::string &PhTrackingDelayResource::lensSensor() const {
  return _impl->lensSensor;
}
void PhTrackingDelayResource::setLensSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lensSensor = name;
  }
  notifyPropertyChanged("lensSensor");
}
std::string PhTrackingDelayResource::lensSensorOptions() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->tracker.get();
  return device ? device->sensorOptionsOf(PhLensEncoderFrame::kKind)
                : std::string();
}
float PhTrackingDelayResource::seconds() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->seconds;
}
void PhTrackingDelayResource::setSeconds(float seconds) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->seconds = std::clamp(seconds, 2.0f, 120.0f);
  }
  notifyPropertyChanged("seconds");
}
float PhTrackingDelayResource::longestDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->longest;
}
void PhTrackingDelayResource::setLongestDelay(float seconds) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->longest = std::clamp(seconds, 0.05f, 3.0f);
  }
  notifyPropertyChanged("longestDelay");
}

bool PhTrackingDelayResource::measure() {
  if (_impl->measuring.exchange(true))
    return false;
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
  _impl->worker = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->listen(stop); });
  return true;
}

void PhTrackingDelayResource::cancel() {
  if (_impl->worker.joinable())
    _impl->worker.request_stop();
}

bool PhTrackingDelayResource::isMeasuring() const {
  return _impl->measuring.load();
}

bool PhTrackingDelayResource::measureAndWait() {
  if (!measure())
    return false;
  _impl->worker.join();
  return hasPoseDelay() || hasLensDelay();
}

bool PhTrackingDelayResource::hasPoseDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->hasPose;
}
double PhTrackingDelayResource::poseDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->poseDelay;
}
double PhTrackingDelayResource::poseMatch() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->poseMatch;
}
bool PhTrackingDelayResource::hasLensDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->hasLens;
}
double PhTrackingDelayResource::lensDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensDelay;
}
double PhTrackingDelayResource::lensMatch() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensMatch;
}

std::vector<PhProcedureStep> PhTrackingDelayResource::steps() const {
  const bool setUp = picture().get() && tracker().get();
  const bool measured = hasPoseDelay() || hasLensDelay();
  return {
      {"setup",
       "Picture and Tracker",
       "The camera's picture and the tracker that follows the camera.",
       phProcedureState(true, setUp),
       {},
       {}},
      {"measure",
       "Measure",
       "Pan and tilt the camera about, unevenly, and turn the zoom, for the "
       "seconds it measures.",
       phProcedureState(setUp && !isMeasuring(), measured),
       {},
       {}},
      {"apply",
       "Apply",
       "Gives a Tracked Pose (or a Tracked Lens) the delay measured.",
       phProcedureState(measured, false),
       "TrackedPoseComponent3d TrackedLensComponent3d",
       {"ApplyTrackingDelayCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhTrackingDelayResource>("TrackingDelayResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhProcedureResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Tracking Delay Meter"))
      .method("pictureOptions", &PhTrackingDelayResource::pictureOptions)
      .property("picture", &PhTrackingDelayResource::picture,
                &PhTrackingDelayResource::setPicture)
      .meta(PhMeta::NoLease, true)
      .meta(PhMeta::OptionsMethod, "pictureOptions")
      .meta(PhMeta::Description,
            "The camera's picture, as the scene's plate is.")
      .meta(PhMeta::ProcedureStep, "setup")
      .method("pictureSensorOptions",
              &PhTrackingDelayResource::pictureSensorOptions)
      .property(
          "pictureSensor",
          [](const PhTrackingDelayResource &c) { return c.pictureSensor(); },
          [](PhTrackingDelayResource &c, const std::string &v) {
            c.setPictureSensor(v);
          })
      .meta(PhMeta::OptionsMethod, "pictureSensorOptions")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("tracker", &PhTrackingDelayResource::tracker,
                &PhTrackingDelayResource::setTracker)
      .meta(PhMeta::NoLease, true)
      .meta(PhMeta::Description, "The device that tracks this camera.")
      .meta(PhMeta::ProcedureStep, "setup")
      .method("poseSensorOptions", &PhTrackingDelayResource::poseSensorOptions)
      .property(
          "poseSensor",
          [](const PhTrackingDelayResource &c) { return c.poseSensor(); },
          [](PhTrackingDelayResource &c, const std::string &v) {
            c.setPoseSensor(v);
          })
      .meta(PhMeta::OptionsMethod, "poseSensorOptions")
      .meta(PhMeta::ProcedureStep, "setup")
      .method("lensSensorOptions", &PhTrackingDelayResource::lensSensorOptions)
      .property(
          "lensSensor",
          [](const PhTrackingDelayResource &c) { return c.lensSensor(); },
          [](PhTrackingDelayResource &c, const std::string &v) {
            c.setLensSensor(v);
          })
      .meta(PhMeta::OptionsMethod, "lensSensorOptions")
      .meta(PhMeta::ProcedureStep, "setup")
      .property("seconds", &PhTrackingDelayResource::seconds,
                &PhTrackingDelayResource::setSeconds)
      .meta(PhMeta::Min, 2.0)
      .meta(PhMeta::Description, "How long it listens.")
      .meta(PhMeta::ProcedureStep, "measure")
      .property("longestDelay", &PhTrackingDelayResource::longestDelay,
                &PhTrackingDelayResource::setLongestDelay)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::ProcedureStep, "measure")
      .readonly_property("poseDelay", &PhTrackingDelayResource::poseDelay)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "measure")
      .readonly_property("poseMatch", &PhTrackingDelayResource::poseMatch)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "measure")
      .readonly_property("lensDelay", &PhTrackingDelayResource::lensDelay)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "measure")
      .readonly_property("lensMatch", &PhTrackingDelayResource::lensMatch)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::ProcedureStep, "measure")
      .method("measure", &PhTrackingDelayResource::measure)
      .meta(PhMeta::AssetAction, "Measure")
      .meta(PhMeta::ProcedureStep, "measure")
      .method("cancel", &PhTrackingDelayResource::cancel)
      .meta(PhMeta::AssetAction, "Cancel")
      .meta(PhMeta::ProcedureStep, "measure")
      .method("measureAndWait", &PhTrackingDelayResource::measureAndWait);
}
