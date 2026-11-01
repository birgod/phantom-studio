#include "PhBodyTrackerResource.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhMlServer.hpp"
#include "PhModelResource.hpp"
#include "PhPoseEstimation.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhThread.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <format>
#include <mutex>
#include <numbers>
#include <optional>
#include <thread>

namespace {

// A One Euro filter (Casiez et al.): little smoothing when a point moves fast,
// much when it is still, so it is steady without lagging a quick move.
struct OneEuro {
  bool primed = false;
  float value = 0.0f, rate = 0.0f;

  float operator()(float x, float dt, float minCutoff, float beta) {
    if (!primed || dt <= 0.0f) {
      primed = true;
      value = x;
      rate = 0.0f;
      return x;
    }
    const auto alpha = [dt](float cutoff) {
      const float tau = 1.0f / (2.0f * std::numbers::pi_v<float> * cutoff);
      return 1.0f / (1.0f + tau / dt);
    };
    const float raw = (x - value) / dt;
    rate += alpha(1.0f) * (raw - rate);
    value += alpha(minCutoff + beta * std::abs(rate)) * (x - value);
    return value;
  }
};

// Halpe's / COCO's left and right keypoints, swapped for a mirror.
int mirrored(int k) {
  static constexpr int kPairs[][2] = {{1, 2},   {3, 4},   {5, 6},   {7, 8},
                                      {9, 10},  {11, 12}, {13, 14}, {15, 16},
                                      {20, 21}, {22, 23}, {24, 25}};
  for (const auto &pair : kPairs) {
    if (k == pair[0])
      return pair[1];
    if (k == pair[1])
      return pair[0];
  }
  return k;
}

} // namespace

struct PhBodyTrackerResource::Impl {
  PhBodyTrackerResource *owner = nullptr;
  std::shared_ptr<PhSkeletonSensor> body =
      std::make_shared<PhSkeletonSensor>("Body");

  // Settings, read by the worker each frame.
  mutable std::mutex mutex;
  PhResourceRef<PhDeviceResource> camera;
  std::string sensor;
  PhSharedRef<PhModelResource> detector;
  PhSharedRef<PhModelResource> poseModel;
  float threshold = 0.3f;
  float cameraHeight = 1.0f;
  float cameraTilt = 0.0f; // degrees
  bool mirror = false;
  float smoothing = 0.5f;
  bool enabled = false;

  std::jthread worker;
  std::atomic<float> rate{0.0f};

  mutable std::mutex statusMutex;
  std::string status = "Not in use.";
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    if (status == text)
      return;
    status = std::move(text);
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
    rate = 0.0f;
    owner->setStreaming(false);
  }

  void run(std::stop_token stop);
};

void PhBodyTrackerResource::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("Body Tracker");
  // Tracking finishes when it does; the scene's steps have deadlines.
  PhThread::setCurrentThreadPriority(PhThread::Priority::Low);
  PhMlServer *ml = PhEngine::getInstance().getSubsystem<PhMlServer>();

  struct Loaded {
    std::string path;
    std::unique_ptr<PhMlSession> session;
    int width = 0, height = 0;
  };
  Loaded detectorSession, poseSession;
  const auto load = [&](Loaded &loaded, const PhModelResource *model,
                        const char *what) -> bool {
    const std::string path = model ? model->path() : std::string();
    if (path != loaded.path) {
      loaded = {};
      loaded.path = path;
      if (!path.empty() && ml) {
        PhModelDesc desc;
        desc.path = path;
        desc.backend = model->backend();
        desc.device = model->device();
        // Beside a scene, not over it: a share of the cores, and no spinning
        // while it waits (the editor and the camera need the rest).
        desc.options["intraOpThreads"] =
            std::to_string(PhThread::backgroundComputeThreads());
        desc.options["allowSpinning"] = "0";
        loaded.session = ml->createSession(desc);
        if (loaded.session && !loaded.session->inputSpecs().empty()) {
          const auto &shape = loaded.session->inputSpecs()[0].shape;
          if (shape.size() == 4) {
            loaded.height = static_cast<int>(shape[2]);
            loaded.width = static_cast<int>(shape[3]);
          }
        }
        if (!loaded.session)
          PH_LOG_WARN("Body Tracker: the {} '{}' does not load", what, path);
      }
    }
    if (!loaded.session || loaded.width <= 0 || loaded.height <= 0) {
      report(path.empty() ? std::format("Choose the {} model.", what)
                          : std::format("The {} model does not load (an ML "
                                        "backend such as ONNX Runtime may be "
                                        "off).",
                                        what));
      return false;
    }
    return true;
  };

  std::vector<OneEuro> filters;
  PhBodyLengths lengths;
  PhBodyLengths restLengths;
  std::shared_ptr<const std::vector<PhSkeletonJoint>> rest;
  bool restToes = false;
  uint64_t seen = 0;
  int64_t lastNs = 0;
  int64_t windowStart = PhFrameStamp::now();
  int tracked = 0;
  float detectMs = 0.0f, poseMs = 0.0f;
  // Where the person was last frame, and how many frames since the detector
  // last looked.
  std::optional<PhPersonBox> follow;
  int sinceDetected = 0;
  int64_t colorlessSince = 0;
  constexpr int kDetectEvery = 10;
  bool streaming = false;

  while (!stop.stop_requested()) {
    // This frame's settings.
    std::shared_ptr<PhDepthSensor> depth;
    PhSharedRef<PhModelResource> detectorModel, poseModelRef;
    float keypointThreshold, smooth;
    PhCameraPlacement placement;
    bool mirrorIt;
    {
      std::lock_guard lock(mutex);
      if (auto *device = camera.get())
        depth = device->find<PhDepthSensor>(sensor);
      detectorModel = detector;
      poseModelRef = poseModel;
      keypointThreshold = threshold;
      placement.height = cameraHeight;
      placement.tilt = cameraTilt * std::numbers::pi_v<float> / 180.0f;
      mirrorIt = mirror;
      smooth = smoothing;
    }
    const auto idle = [&](std::string why) {
      report(std::move(why));
      if (streaming) {
        streaming = false;
        owner->setStreaming(false);
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    };
    if (!depth) {
      idle("Choose a camera with a Depth sensor.");
      continue;
    }
    if (!load(detectorSession, detectorModel.get(), "person detector") ||
        !load(poseSession, poseModelRef.get(), "pose")) {
      idle(status);
      continue;
    }
    const uint64_t count = depth->frameCount();
    if (count == seen) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    seen = count;
    const auto frame = depth->latest();
    if (!frame || !frame->depth)
      continue;
    // A frame now and then without colour is the camera's colour falling
    // behind (the frame went out alone); only a run of them is a setting.
    if (!frame->color) {
      if (!colorlessSince)
        colorlessSince = PhFrameStamp::now();
      if (PhFrameStamp::now() - colorlessSince > 2'000'000'000)
        idle("The camera's depth frames carry no colour: turn on its "
             "registerColor.");
      continue;
    }
    colorlessSince = 0;

    // Find the person -- where their keypoints were last frame, the detector
    // only when they were lost or every so often (someone else may have come
    // nearer) -- then their keypoints.
    const auto smoothMs = [](float &ms, int64_t start) {
      const float took =
          static_cast<float>(PhFrameStamp::now() - start) * 1e-6f;
      ms = ms > 0.0f ? ms + 0.1f * (took - ms) : took;
    };
    std::vector<PhPersonBox> people;
    if (follow && sinceDetected < kDetectEvery) {
      people.push_back(*follow);
      ++sinceDetected;
    } else {
      float scale = 1.0f;
      auto input = phDetectorInput(*frame->color, detectorSession.width, scale);
      if (!input)
        continue;
      const int64_t detectStart = PhFrameStamp::now();
      const auto found = detectorSession.session->run(
          {{detectorSession.session->inputSpecs()[0].name, input}});
      smoothMs(detectMs, detectStart);
      people = phDetectorPeople(found, scale);
      sinceDetected = 0;
    }
    const int64_t now = PhFrameStamp::now();
    ++tracked;
    if (now - windowStart >= 1'000'000'000) {
      rate = static_cast<float>(tracked) * 1e9f /
             static_cast<float>(now - windowStart);
      tracked = 0;
      windowStart = now;
    }
    if (people.empty()) {
      // A body not seen: every joint lost, so a retarget leaves its figure as
      // it is (and anything watching sees the tracker running).
      if (!rest) {
        rest = phBodyRest(lengths, false);
        restLengths = lengths;
      }
      PhSkeletonFrame none;
      none.joints = rest;
      none.positions.assign(rest->size(), PhVector3f::Zero());
      none.confidence.assign(rest->size(), 0.0f);
      body->publish(std::move(none));
      follow.reset();
      report(std::format("No one in view ({:.0f} frames a second; the "
                         "detector takes {:.0f} ms).",
                         rate.load(), detectMs));
      for (auto &f : filters)
        f.primed = false;
      continue;
    }
    const PhPoseCrop crop =
        phPoseCropOf(people.front(), poseSession.width, poseSession.height);
    auto poseInput =
        phPoseInput(*frame->color, crop, poseSession.width, poseSession.height);
    if (!poseInput)
      continue;
    const int64_t poseStart = PhFrameStamp::now();
    const auto out = poseSession.session->run(
        {{poseSession.session->inputSpecs()[0].name, poseInput}});
    smoothMs(poseMs, poseStart);
    std::vector<PhKeypoint2d> keypoints =
        phPoseKeypoints(out, crop, poseSession.width, poseSession.height);
    if (keypoints.size() < 17) {
      idle("The pose model gives fewer than COCO's 17 keypoints.");
      continue;
    }
    follow = phPersonBoxFromKeypoints(keypoints, keypointThreshold);
    // The colour may be another size than the depth grid it is on.
    const float sx =
        static_cast<float>(frame->depth->width()) / frame->color->width();
    const float sy =
        static_cast<float>(frame->depth->height()) / frame->color->height();
    for (auto &k : keypoints) {
      k.x *= sx;
      k.y *= sy;
    }
    auto points =
        phLiftKeypoints(keypoints, *frame, placement, keypointThreshold);
    if (mirrorIt) {
      std::vector<PhKeypoint3d> flipped(points.size());
      for (size_t k = 0; k < points.size(); ++k) {
        const size_t to = static_cast<size_t>(mirrored(static_cast<int>(k)));
        if (to < flipped.size()) {
          flipped[to] = points[k];
          flipped[to].position.x() = -points[k].position.x();
        }
      }
      points = std::move(flipped);
    }

    // Steadied: strong at rest, light on a quick move.
    const float dt = lastNs ? static_cast<float>(now - lastNs) * 1e-9f : 0.0f;
    lastNs = now;
    filters.resize(points.size() * 3);
    const float minCutoff =
        4.0f * std::pow(0.05f, std::clamp(smooth, 0.0f, 1.0f));
    for (size_t k = 0; k < points.size(); ++k) {
      if (points[k].confidence <= 0.0f) {
        for (int a = 0; a < 3; ++a)
          filters[k * 3 + a].primed = false;
        continue;
      }
      for (int a = 0; a < 3; ++a)
        points[k].position[a] =
            filters[k * 3 + a](points[k].position[a], dt, minCutoff, 0.7f);
    }

    // The body's own lengths, learnt as it is seen; the rest redrawn when they
    // have moved by more than a centimetre.
    phMeasureBody(points, lengths, 0.05f);
    const bool toes = points.size() >= 24;
    const auto drift = [&] {
      const float a[] = {
          lengths.hipWidth, lengths.shoulderWidth, lengths.torso,
          lengths.neck,     lengths.upperArm,      lengths.lowerArm,
          lengths.upperLeg, lengths.lowerLeg,      lengths.foot};
      const float b[] = {
          restLengths.hipWidth, restLengths.shoulderWidth, restLengths.torso,
          restLengths.neck,     restLengths.upperArm,      restLengths.lowerArm,
          restLengths.upperLeg, restLengths.lowerLeg,      restLengths.foot};
      for (size_t i = 0; i < std::size(a); ++i)
        if (std::abs(a[i] - b[i]) > 0.01f)
          return true;
      return false;
    };
    if (!rest || toes != restToes || drift()) {
      rest = phBodyRest(lengths, toes);
      restLengths = lengths;
      restToes = toes;
    }
    PhSkeletonFrame skeleton = phBodyFromKeypoints(points, rest);
    skeleton.stamp.deviceTimeNs = frame->stamp.deviceTimeNs;
    body->publish(std::move(skeleton));

    if (!streaming) {
      streaming = true;
      owner->setStreaming(true);
    }
    report(std::format("Tracking ({:.0f} frames a second; detector {:.0f} "
                       "ms, pose {:.0f} ms).",
                       rate.load(), detectMs, poseMs));
  }
}

PhBodyTrackerResource::PhBodyTrackerResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  _impl->body->setToDevice(phSensorOpticalToScene());
  setSensors({_impl->body});
}

// The sessions are the ML backend's (a plugin's) objects: they go with the
// worker, before the asset server -- and so before any plugin -- is done.
PhBodyTrackerResource::~PhBodyTrackerResource() { _impl->stop(); }

PhSharedRef<PhDeviceResource> PhBodyTrackerResource::getCamera() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->camera.shared();
}
void PhBodyTrackerResource::setCamera(PhSharedRef<PhDeviceResource> camera) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->camera.shared() == camera.shared())
      return;
    _impl->camera.set(camera.shared());
  }
  notifyPropertyChanged("camera");
}

const std::string &PhBodyTrackerResource::getSensor() const {
  return _impl->sensor;
}
void PhBodyTrackerResource::setSensor(const std::string &name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sensor == name)
      return;
    _impl->sensor = name;
  }
  notifyPropertyChanged("sensor");
}
std::string PhBodyTrackerResource::getSensorListStr() const {
  std::lock_guard lock(_impl->mutex);
  auto *camera = _impl->camera.get();
  return camera ? camera->getSensorListStr(PhDepthFrame::kKind) : std::string();
}

PhSharedRef<PhModelResource> PhBodyTrackerResource::getDetector() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->detector;
}
void PhBodyTrackerResource::setDetector(PhSharedRef<PhModelResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->detector = std::move(model);
  }
  notifyPropertyChanged("detector");
}
PhSharedRef<PhModelResource> PhBodyTrackerResource::getPoseModel() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->poseModel;
}
void PhBodyTrackerResource::setPoseModel(PhSharedRef<PhModelResource> model) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->poseModel = std::move(model);
  }
  notifyPropertyChanged("poseModel");
}

float PhBodyTrackerResource::getThreshold() const { return _impl->threshold; }
void PhBodyTrackerResource::setThreshold(float threshold) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->threshold = std::clamp(threshold, 0.0f, 1.0f);
  }
  notifyPropertyChanged("threshold");
}
float PhBodyTrackerResource::getCameraHeight() const {
  return _impl->cameraHeight;
}
void PhBodyTrackerResource::setCameraHeight(float metres) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->cameraHeight = metres;
  }
  notifyPropertyChanged("cameraHeight");
}
float PhBodyTrackerResource::getCameraTilt() const { return _impl->cameraTilt; }
void PhBodyTrackerResource::setCameraTilt(float degrees) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->cameraTilt = std::clamp(degrees, -90.0f, 90.0f);
  }
  notifyPropertyChanged("cameraTilt");
}
bool PhBodyTrackerResource::getMirror() const { return _impl->mirror; }
void PhBodyTrackerResource::setMirror(bool mirror) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->mirror = mirror;
  }
  notifyPropertyChanged("mirror");
}
float PhBodyTrackerResource::getSmoothing() const { return _impl->smoothing; }
void PhBodyTrackerResource::setSmoothing(float smoothing) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->smoothing = std::clamp(smoothing, 0.0f, 1.0f);
  }
  notifyPropertyChanged("smoothing");
}

std::string PhBodyTrackerResource::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}
float PhBodyTrackerResource::getRate() const { return _impl->rate; }

void PhBodyTrackerResource::onEnable() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.setActive(true);
  }
  _impl->start();
}

void PhBodyTrackerResource::onDisable() {
  _impl->stop();
  {
    std::lock_guard lock(_impl->mutex);
    _impl->camera.setActive(false);
  }
  _impl->report("Not in use.");
}

PH_REGISTRATION {
  PhType<PhBodyTrackerResource>("BodyTrackerResource")
      .module("CV")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "walk")
      .type_meta("label", std::string("Body Tracker"))
      .property("camera", &PhBodyTrackerResource::getCamera,
                &PhBodyTrackerResource::setCamera)
      .meta(PhMeta::Description,
            "A depth camera handing its colour over on the depth grid (a "
            "RealSense with registerColor on).")
      .method("getSensorListStr", &PhBodyTrackerResource::getSensorListStr)
      .property(
          "sensor",
          [](const PhBodyTrackerResource &r) { return r.getSensor(); },
          [](PhBodyTrackerResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The camera's Depth sensor. Empty: its first.")
      .property("detector", &PhBodyTrackerResource::getDetector,
                &PhBodyTrackerResource::setDetector)
      .meta(PhMeta::Description,
            "The person detector: a YOLOX exported by mmdeploy (rtmlib's "
            "yolox_*_humanart end2end.onnx).")
      .property("poseModel", &PhBodyTrackerResource::getPoseModel,
                &PhBodyTrackerResource::setPoseModel)
      .meta(PhMeta::Description,
            "The pose model: an RTMPose exported by mmdeploy, COCO's 17 "
            "keypoints or Halpe's 26 (which add the toes).")
      .property("threshold", &PhBodyTrackerResource::getThreshold,
                &PhBodyTrackerResource::setThreshold)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How sure the pose model must be of a keypoint for it to count.")
      .property("cameraHeight", &PhBodyTrackerResource::getCameraHeight,
                &PhBodyTrackerResource::setCameraHeight)
      .meta(PhMeta::Description,
            "How high the camera is above the floor, in metres: where the "
            "body stands is measured from the floor.")
      .property("cameraTilt", &PhBodyTrackerResource::getCameraTilt,
                &PhBodyTrackerResource::setCameraTilt)
      .meta(PhMeta::Min, -90.0)
      .meta(PhMeta::Max, 90.0)
      .meta(PhMeta::Description,
            "How far the camera is pitched down, in degrees (up is negative).")
      .property("mirror", &PhBodyTrackerResource::getMirror,
                &PhBodyTrackerResource::setMirror)
      .meta(PhMeta::Description,
            "As in a mirror: the performer's right hand moves the figure's "
            "left.")
      .property("smoothing", &PhBodyTrackerResource::getSmoothing,
                &PhBodyTrackerResource::setSmoothing)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much jitter is smoothed away: more is steadier and lags a "
            "slow move more.")
      .readonly_property("status", &PhBodyTrackerResource::getStatus)
      .meta(PhMeta::Transient, true)
      .readonly_property("rate", &PhBodyTrackerResource::getRate)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Camera frames looked at per second.");
}
