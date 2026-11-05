#include "PhBodyTrackerResource.hpp"
#include "PhDepthCamera.hpp"
#include "PhEngine.hpp"
#include "PhFrameStamp.hpp"
#include "PhImage.hpp"
#include "PhLog.hpp"
#include "PhMlServer.hpp"
#include "PhModelResource.hpp"
#include "PhPoseEstimation.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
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

} // namespace

struct PhBodyTrackerResource::Impl {
  PhBodyTrackerResource *owner = nullptr;
  std::shared_ptr<PhSkeletonSensor> body =
      std::make_shared<PhSkeletonSensor>("Body");

  // Settings, read by the worker each frame.
  mutable std::mutex mutex;
  PhResourceClaim<PhDeviceResource> camera;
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
          const auto size =
              phPictureInputSize(loaded.session->inputSpecs()[0].shape);
          loaded.width = size.first;
          loaded.height = size.second;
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
  PhBodyParts restParts;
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

  // A pose model that gives BlazePose's landmarks (a square RGB picture in,
  // metres out), rather than RTMPose's keypoints.
  const auto isLandmarkModel = [](const Loaded &loaded) {
    if (!loaded.session)
      return false;
    const auto inputs = loaded.session->inputSpecs();
    return !inputs.empty() && phPictureInputIsNhwc(inputs[0].shape);
  };
  std::optional<PhPoseRoi> followRoi;

  while (!stop.stop_requested()) {
    // This frame's settings.
    std::shared_ptr<PhDepthSensor> depth;
    std::shared_ptr<PhCameraSensor> picture;
    PhSharedRef<PhModelResource> detectorModel, poseModelRef;
    float keypointThreshold, smooth;
    PhCameraPlacement placement;
    bool mirrorIt;
    {
      std::lock_guard lock(mutex);
      if (auto *device = camera.get()) {
        // A depth sensor of that name (or the first); else a camera.
        depth = device->find<PhDepthSensor>(sensor);
        if (!depth)
          picture = device->find<PhCameraSensor>(sensor);
      }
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
    if (!depth && !picture) {
      idle("Choose a camera: a depth camera, or a webcam with a pose model "
           "that gives 3D (BlazePose).");
      continue;
    }
    if (!load(detectorSession, detectorModel.get(), "person detector") ||
        !load(poseSession, poseModelRef.get(), "pose")) {
      idle(status);
      continue;
    }
    const bool landmarkModel = isLandmarkModel(poseSession);
    if (!depth && !landmarkModel) {
      idle("Without depth, the pose model has to give 3D: choose a "
           "BlazePose model, or a depth camera.");
      continue;
    }
    const uint64_t count = depth ? depth->frameCount() : picture->frameCount();
    if (count == seen) {
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
      continue;
    }
    seen = count;
    // The picture the body is found in: a depth frame's registered colour,
    // or the camera's own.
    std::shared_ptr<const PhDepthFrame> depthFrame;
    std::shared_ptr<const PhCameraFrame> cameraFrame;
    std::shared_ptr<const PhImage> image;
    if (depth) {
      depthFrame = depth->latest();
      if (!depthFrame || !depthFrame->depth)
        continue;
      // A frame now and then without colour is the camera's colour falling
      // behind (the frame went out alone); only a run of them is a setting.
      if (!depthFrame->color) {
        if (!colorlessSince)
          colorlessSince = PhFrameStamp::now();
        if (PhFrameStamp::now() - colorlessSince > 2'000'000'000)
          idle("The camera's depth frames carry no colour: turn on its "
               "registerColor.");
        continue;
      }
      colorlessSince = 0;
      image = depthFrame->color;
    } else {
      cameraFrame = picture->latest();
      if (!cameraFrame || !cameraFrame->image)
        continue;
      image = cameraFrame->image;
    }

    // Find the person -- where they were last frame, the detector only when
    // they were lost or every so often (someone else may have come nearer)
    // -- then their keypoints.
    const auto smoothMs = [](float &ms, int64_t start) {
      const float took =
          static_cast<float>(PhFrameStamp::now() - start) * 1e-6f;
      ms = ms > 0.0f ? ms + 0.1f * (took - ms) : took;
    };
    const bool following =
        (landmarkModel ? followRoi.has_value() : follow.has_value()) &&
        sinceDetected < kDetectEvery;
    std::vector<PhPersonBox> people;
    if (following) {
      ++sinceDetected;
    } else {
      float scale = 1.0f;
      auto input = phDetectorInput(*image, detectorSession.width, scale);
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
    const auto nobody = [&] {
      // A body not seen: every joint lost, so a retarget leaves its figure as
      // it is (and anything watching sees the tracker running).
      if (!rest) {
        rest = phBodyRest(lengths);
        restLengths = lengths;
      }
      PhSkeletonFrame none;
      none.joints = rest;
      none.positions.assign(rest->size(), PhVector3f::Zero());
      none.confidence.assign(rest->size(), 0.0f);
      body->publish(std::move(none));
      follow.reset();
      followRoi.reset();
      report(std::format("No one in view ({:.0f} frames a second; the "
                         "detector takes {:.0f} ms).",
                         rate.load(), detectMs));
      for (auto &f : filters)
        f.primed = false;
    };
    if (!following && people.empty()) {
      nobody();
      continue;
    }

    const PhKeypointLayout *layout = &phHalpeLayout();
    std::vector<PhKeypoint3d> points;
    if (landmarkModel) {
      // BlazePose: a square turned with the body, from the last frame's
      // landmarks or the detector's box.
      const PhPoseRoi roi =
          following ? *followRoi : phLandmarkRoiOfBox(people.front());
      auto input = phLandmarkInput(*image, roi, poseSession.width);
      if (!input)
        continue;
      const int64_t poseStart = PhFrameStamp::now();
      const auto out = poseSession.session->run(
          {{poseSession.session->inputSpecs()[0].name, input}});
      smoothMs(poseMs, poseStart);
      const PhLandmarks landmarks =
          phReadLandmarks(out, roi, poseSession.width);
      if (landmarks.presence < 0.5f || landmarks.image.size() < 33) {
        nobody();
        continue;
      }
      followRoi = phLandmarkRoiOfLandmarks(landmarks);
      layout = &phBlazePoseLayout();
      // Followed by all of them; lifted by those in view.
      PhLandmarks inView = landmarks;
      phDropKeypointsAtEdge(inView.image, image->width(), image->height());
      if (depthFrame) {
        std::vector<PhKeypoint2d> keypoints(inView.image.begin(),
                                            inView.image.begin() + 33);
        const float sx =
            static_cast<float>(depthFrame->depth->width()) / image->width();
        const float sy =
            static_cast<float>(depthFrame->depth->height()) / image->height();
        for (auto &k : keypoints) {
          k.x *= sx;
          k.y *= sy;
        }
        points = phLiftKeypoints(keypoints, *depthFrame, placement,
                                 std::max(keypointThreshold, 0.5f));
      } else {
        points = phPlaceLandmarks(inView, cameraFrame->intrinsics,
                                  image->width(), image->height(), placement,
                                  std::max(keypointThreshold, 0.5f));
      }
    } else {
      const PhPoseCrop crop =
          phPoseCropOf(following ? *follow : people.front(), poseSession.width,
                       poseSession.height);
      auto poseInput =
          phPoseInput(*image, crop, poseSession.width, poseSession.height);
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
      if (!follow && following) {
        nobody();
        continue;
      }
      layout = keypoints.size() >= 26 ? &phHalpeLayout() : &phCocoLayout();
      // Followed by all of them (above); lifted by those in view.
      phDropKeypointsAtEdge(keypoints, image->width(), image->height());
      // The colour may be another size than the depth grid it is on.
      const float sx =
          static_cast<float>(depthFrame->depth->width()) / image->width();
      const float sy =
          static_cast<float>(depthFrame->depth->height()) / image->height();
      for (auto &k : keypoints) {
        k.x *= sx;
        k.y *= sy;
      }
      points =
          phLiftKeypoints(keypoints, *depthFrame, placement, keypointThreshold);
    }
    if (mirrorIt) {
      // As in a mirror: left for right, and across.
      std::vector<PhKeypoint3d> flipped = points;
      for (auto &p : flipped)
        p.position.x() = -p.position.x();
      for (auto [l, r] : layout->mirror)
        if (static_cast<size_t>(std::max(l, r)) < flipped.size())
          std::swap(flipped[l], flipped[r]);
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
    phMeasureBody(points, lengths, 0.05f, *layout);
    const PhBodyParts parts = phBodyPartsOf(*layout, points.size());
    const auto drift = [&] {
      const float a[] = {
          lengths.hipWidth, lengths.shoulderWidth, lengths.torso,
          lengths.neck,     lengths.upperArm,      lengths.lowerArm,
          lengths.upperLeg, lengths.lowerLeg,      lengths.foot,
          lengths.earWidth, lengths.eyesUp,        lengths.eyesForward};
      const float b[] = {restLengths.hipWidth, restLengths.shoulderWidth,
                         restLengths.torso,    restLengths.neck,
                         restLengths.upperArm, restLengths.lowerArm,
                         restLengths.upperLeg, restLengths.lowerLeg,
                         restLengths.foot,     restLengths.earWidth,
                         restLengths.eyesUp,   restLengths.eyesForward};
      for (size_t i = 0; i < std::size(a); ++i)
        if (std::abs(a[i] - b[i]) > 0.01f)
          return true;
      return false;
    };
    if (!rest || parts != restParts || drift()) {
      rest = phBodyRest(lengths, parts);
      restLengths = lengths;
      restParts = parts;
    }
    PhSkeletonFrame skeleton = phBodyFromKeypoints(points, rest, *layout);
    skeleton.stamp.deviceTimeNs = depthFrame ? depthFrame->stamp.deviceTimeNs
                                             : cameraFrame->stamp.deviceTimeNs;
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
  if (!camera)
    return {};
  // Depth sensors first (what is tracked best), then pictures.
  std::string list = camera->getSensorListStr(PhDepthFrame::kKind);
  const std::string pictures = camera->getSensorListStr(PhCameraFrame::kKind);
  if (!list.empty() && !pictures.empty())
    list += '\n';
  return list + pictures;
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
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "walk")
      .type_meta("label", std::string("Body Tracker"))
      .property("camera", &PhBodyTrackerResource::getCamera,
                &PhBodyTrackerResource::setCamera)
      .meta(PhMeta::Description,
            "A depth camera handing its colour over on the depth grid (a "
            "RealSense with registerColor on), or a webcam -- which needs a "
            "pose model that gives 3D (BlazePose).")
      .method("getSensorListStr", &PhBodyTrackerResource::getSensorListStr)
      .property(
          "sensor",
          [](const PhBodyTrackerResource &r) { return r.getSensor(); },
          [](PhBodyTrackerResource &r, const std::string &v) {
            r.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "The camera's sensor: a Depth one, or a picture (a webcam's "
            "Color). Empty: its first Depth sensor, else its first picture.")
      .property("detector", &PhBodyTrackerResource::getDetector,
                &PhBodyTrackerResource::setDetector)
      .meta(PhMeta::Description,
            "The person detector: a YOLOX exported by mmdeploy (rtmlib's "
            "yolox_*_humanart end2end.onnx).")
      .property("poseModel", &PhBodyTrackerResource::getPoseModel,
                &PhBodyTrackerResource::setPoseModel)
      .meta(PhMeta::Description,
            "The pose model: an RTMPose exported by mmdeploy (COCO's 17 "
            "keypoints or Halpe's 26, which add the toes; needs depth), or "
            "MediaPipe's BlazePose from opencv_zoo "
            "(pose_estimation_mediapipe, which gives the body in 3D, so a "
            "webcam is enough).")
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
