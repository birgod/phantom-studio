#include "PhTrackingDelayResource.hpp"
#include "PhDelayMeasure.hpp"
#include "PhFrameStamp.hpp"
#include "PhMediaPlayback.hpp"
#include "PhReflection.hpp"
#include "PhSensors.hpp"
#include "PhThread.hpp"
#include "PhVideoFrame.hpp"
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
  std::string status = "Press Measure, then pan, tilt and zoom unevenly.";
  std::jthread worker;
  std::atomic<bool> measuring{false};
  bool hasPose = false;
  double poseDelay = 0.0;
  double poseMatch = 0.0;
  bool hasLens = false;
  double lensDelay = 0.0;
  double lensMatch = 0.0;

  void say(std::string text) {
    {
      std::lock_guard lock(mutex);
      if (status == text)
        return;
      status = std::move(text);
    }
    owner->notifyPropertyChanged("status");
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
      say("Choose the camera's picture.");
      measuring = false;
      return;
    }
    if (!device.get()) {
      say("Choose the tracker.");
      measuring = false;
      return;
    }

    PhMediaPlayback playback;
    playback.setAutoPlay(true);
    playback.setSource(source);
    playback.setSensor(sensorName);
    playback.setActive(true);
    device->enable();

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
        say(std::format("Listening, {:.0f} s to go: {} pictures, {} tracker "
                        "readings. Keep moving, unevenly.",
                        static_cast<double>(untilNs - nowNs) * 1e-9,
                        steps.size(), turns.size() + rings.size()));
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    playback.setActive(false);
    device->disable();
    if (stop.stop_requested()) {
      say("Cancelled.");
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
    say(describe("Pan and tilt", pose) + "\n" + describe("Zoom", lens));
    measuring = false;
    owner->notifyPropertyChanged("poseDelay");
    owner->notifyPropertyChanged("lensDelay");
  }
};

PhTrackingDelayResource::PhTrackingDelayResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
}

PhTrackingDelayResource::~PhTrackingDelayResource() {
  if (_impl->worker.joinable()) {
    _impl->worker.request_stop();
    _impl->worker.join();
  }
}

PhRef<PhResource> PhTrackingDelayResource::getPicture() const {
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
const std::string &PhTrackingDelayResource::getPictureSensor() const {
  return _impl->pictureSensor;
}
void PhTrackingDelayResource::setPictureSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->pictureSensor = name;
  }
  notifyPropertyChanged("pictureSensor");
}
std::string PhTrackingDelayResource::getPictureChoices() const {
  return PhMediaPlayback::sourceChoices();
}
std::string PhTrackingDelayResource::getPictureSensorChoices() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = dynamic_cast<PhSensorSourceResource *>(_impl->picture.get());
  return device ? device->getSensorListStr(PhCameraFrame::kKind)
                : std::string();
}

PhRef<PhSensorSourceResource> PhTrackingDelayResource::getTracker() const {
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
const std::string &PhTrackingDelayResource::getPoseSensor() const {
  return _impl->poseSensor;
}
void PhTrackingDelayResource::setPoseSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->poseSensor = name;
  }
  notifyPropertyChanged("poseSensor");
}
std::string PhTrackingDelayResource::getPoseSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->tracker.get();
  return device ? device->getSensorListStr(PhPoseFrame::kKind) : std::string();
}
const std::string &PhTrackingDelayResource::getLensSensor() const {
  return _impl->lensSensor;
}
void PhTrackingDelayResource::setLensSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->lensSensor = name;
  }
  notifyPropertyChanged("lensSensor");
}
std::string PhTrackingDelayResource::getLensSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *device = _impl->tracker.get();
  return device ? device->getSensorListStr(PhLensEncoderFrame::kKind)
                : std::string();
}
float PhTrackingDelayResource::getSeconds() const {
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
float PhTrackingDelayResource::getLongestDelay() const {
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
double PhTrackingDelayResource::getPoseDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->poseDelay;
}
double PhTrackingDelayResource::getPoseMatch() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->poseMatch;
}
bool PhTrackingDelayResource::hasLensDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->hasLens;
}
double PhTrackingDelayResource::getLensDelay() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensDelay;
}
double PhTrackingDelayResource::getLensMatch() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->lensMatch;
}
std::string PhTrackingDelayResource::getStatus() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->status;
}

std::vector<PhWorkflowStep> PhTrackingDelayResource::getSteps() const {
  const bool setUp = getPicture().get() && getTracker().get();
  const bool measured = hasPoseDelay() || hasLensDelay();
  return {
      {"setup",
       "Picture and Tracker",
       "The camera's picture and the tracker that follows the camera.",
       phWorkflowState(true, setUp),
       {},
       {}},
      {"measure",
       "Measure",
       "Pan and tilt the camera about, unevenly, and turn the zoom, for the "
       "seconds it measures.",
       phWorkflowState(setUp && !isMeasuring(), measured),
       {},
       {}},
      {"apply",
       "Apply",
       "Gives a Tracked Pose (or a Tracked Lens) the delay measured.",
       phWorkflowState(measured, false),
       "TrackedPoseComponent3d TrackedLensComponent3d",
       {"ApplyTrackingDelayCommand"}},
  };
}

PH_REGISTRATION {
  PhType<PhTrackingDelayResource>("TrackingDelayResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhWorkflowResource>()
      .type_meta(PhMeta::Category, "Calibration")
      .type_meta(PhMeta::AssetIcon, "target")
      .type_meta("label", std::string("Tracking Delay Meter"))
      .method("getPictureChoices", &PhTrackingDelayResource::getPictureChoices)
      .property("picture", &PhTrackingDelayResource::getPicture,
                &PhTrackingDelayResource::setPicture)
      .meta(PhMeta::NoClaim, true)
      .meta("options_method", "getPictureChoices")
      .meta(PhMeta::Description,
            "The camera's picture, as the scene's plate is.")
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getPictureSensorChoices",
              &PhTrackingDelayResource::getPictureSensorChoices)
      .property(
          "pictureSensor",
          [](const PhTrackingDelayResource &c) { return c.getPictureSensor(); },
          [](PhTrackingDelayResource &c, const std::string &v) {
            c.setPictureSensor(v);
          })
      .meta("options_method", "getPictureSensorChoices")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("tracker", &PhTrackingDelayResource::getTracker,
                &PhTrackingDelayResource::setTracker)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description, "The device that tracks this camera.")
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getPoseSensorListStr",
              &PhTrackingDelayResource::getPoseSensorListStr)
      .property(
          "poseSensor",
          [](const PhTrackingDelayResource &c) { return c.getPoseSensor(); },
          [](PhTrackingDelayResource &c, const std::string &v) {
            c.setPoseSensor(v);
          })
      .meta("options_method", "getPoseSensorListStr")
      .meta(PhMeta::WorkflowStep, "setup")
      .method("getLensSensorListStr",
              &PhTrackingDelayResource::getLensSensorListStr)
      .property(
          "lensSensor",
          [](const PhTrackingDelayResource &c) { return c.getLensSensor(); },
          [](PhTrackingDelayResource &c, const std::string &v) {
            c.setLensSensor(v);
          })
      .meta("options_method", "getLensSensorListStr")
      .meta(PhMeta::WorkflowStep, "setup")
      .property("seconds", &PhTrackingDelayResource::getSeconds,
                &PhTrackingDelayResource::setSeconds)
      .meta(PhMeta::Min, 2.0)
      .meta(PhMeta::Description, "How long it listens.")
      .meta(PhMeta::WorkflowStep, "measure")
      .property("longestDelay", &PhTrackingDelayResource::getLongestDelay,
                &PhTrackingDelayResource::setLongestDelay)
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::WorkflowStep, "measure")
      .readonly_property("status", &PhTrackingDelayResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("poseDelay", &PhTrackingDelayResource::getPoseDelay)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "measure")
      .readonly_property("poseMatch", &PhTrackingDelayResource::getPoseMatch)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "measure")
      .readonly_property("lensDelay", &PhTrackingDelayResource::getLensDelay)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "measure")
      .readonly_property("lensMatch", &PhTrackingDelayResource::getLensMatch)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::WorkflowStep, "measure")
      .method("measure", &PhTrackingDelayResource::measure)
      .meta(PhMeta::AssetAction, "Measure")
      .meta(PhMeta::WorkflowStep, "measure")
      .method("cancel", &PhTrackingDelayResource::cancel)
      .meta(PhMeta::AssetAction, "Cancel")
      .meta(PhMeta::WorkflowStep, "measure")
      .method("measureAndWait", &PhTrackingDelayResource::measureAndWait);
}
