#include "PhVideoCameraResource.hpp"
#include "PhImage.hpp"
#include "PhMediaResource.hpp"
#include "PhMediaSource.hpp"
#include "PhReflection.hpp"
#include "PhResourceRef.hpp"
#include "PhTransport.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <numbers>
#include <thread>

namespace {

// How often the thread looks for a new frame. A video publishes at its own
// rate and says so only by its frame count, so this bounds how late a frame
// reaches the sensor -- well under one frame at 60 fps, and an integer compare
// each time when nothing is new.
constexpr auto kPollInterval = std::chrono::milliseconds(2);

struct Lens {
  float horizontalFov = 70.0f; // degrees
  float fx = 0.0f, fy = 0.0f, cx = 0.0f, cy = 0.0f;
  std::array<float, 5> coeffs{}; // k1 k2 p1 p2 k3

  PhSensorIntrinsics intrinsicsFor(int width, int height) const {
    PhSensorIntrinsics k;
    k.width = width;
    k.height = height;
    if (fx > 0.0f && fy > 0.0f) {
      k.fx = fx;
      k.fy = fy;
    } else {
      const float half =
          0.5f * std::clamp(horizontalFov, 1.0f, 179.0f) *
          std::numbers::pi_v<float> / 180.0f;
      k.fx = 0.5f * static_cast<float>(width) / std::tan(half);
      k.fy = k.fx; // square pixels
    }
    // The middle of the image, in whole-coordinate pixel centres.
    k.cx = cx != 0.0f ? cx : 0.5f * static_cast<float>(width - 1);
    k.cy = cy != 0.0f ? cy : 0.5f * static_cast<float>(height - 1);
    if (std::any_of(coeffs.begin(), coeffs.end(),
                    [](float c) { return c != 0.0f; })) {
      k.distortion = PhSensorDistortion::BrownConrady;
      k.coeffs = coeffs;
    }
    return k;
  }
};

// The pixels of a frame as an image the sensor can hand on. A pool's frame
// already is one, and is shared rather than copied; anything else is copied
// once, here, on the watching thread.
std::shared_ptr<const PhImage> imageOf(const PhVideoFrame &frame) {
  if (frame.image)
    return frame.image;
  if (!frame.isCpu() || frame.planeCount != 1 || !frame.planeData[0])
    return nullptr;
  auto image =
      std::make_shared<PhImage>(frame.width, frame.height, frame.format);
  const size_t rowBytes = phImageRowBytes(frame.width, frame.format);
  for (int y = 0; y < frame.height; ++y)
    std::memcpy(image->data() + y * rowBytes,
                frame.planeData[0] + static_cast<size_t>(y) *
                                         frame.planeStride[0],
                rowBytes);
  return image;
}

} // namespace

struct PhVideoCameraResource::Impl {
  PhVideoCameraResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");

  // Main thread: the asset and whether this is in use.
  PhResourceRef<PhMediaResource> video;
  PhObject::PropertyChangeConnectionId listening{};
  bool listeningTo = false;
  bool enabled = false;

  // Shared with the thread.
  std::mutex mutex;
  std::condition_variable_any wake;
  Lens lens;
  std::shared_ptr<PhMediaSource> source;
  bool streaming = false;
  std::jthread loop;

  void start() {
    if (!loop.joinable())
      loop = std::jthread([this](std::stop_token stop) { run(stop); });
  }

  void stop() {
    if (!loop.joinable())
      return;
    loop.request_stop();
    wake.notify_all();
    loop.join();
    loop = {};
  }

  // Ask the video for its source again: a live input swaps its capture when
  // its device changes, and the old one would keep showing what nobody chose.
  // A playhead is this device's own and is only rebuilt when the video asset
  // itself is another one (`rebuild`).
  void refreshSource(bool rebuild = false) {
    std::shared_ptr<PhMediaSource> current;
    {
      std::lock_guard<std::mutex> lock(mutex);
      current = source;
    }
    auto *resource = video.get();
    std::shared_ptr<PhMediaSource> next;
    if (enabled && resource) {
      if (current && !current->isLive() && !rebuild)
        return;
      next = resource->openSource();
    }
    if (next == current)
      return;

    // The thread may be inside the old source; a playhead is closed, so it
    // has to be out of it first.
    const bool running = loop.joinable();
    stop();
    if (current && !current->isLive())
      current->close();
    if (next && !next->isLive()) {
      next->open();
      if (auto *transport = next->transport()) {
        transport->setLoop(true);
        transport->play();
      }
    }
    {
      std::lock_guard<std::mutex> lock(mutex);
      source = std::move(next);
    }
    if (running)
      start();
  }

  void listen(bool on) {
    if (listeningTo) {
      if (auto *resource = video.get())
        resource->disconnectPropertyChanged(listening);
      listeningTo = false;
    }
    if (!on || !video)
      return;
    // The thread never asks the asset for its source -- that is the asset's
    // owner's thread's to do -- so it is asked here, when it changes.
    listening = video->onPropertyChanged(
        [this](const PhPropertyChangeEvent &) { refreshSource(); });
    listeningTo = true;
  }

  void setStreaming(bool on) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (streaming == on)
        return;
      streaming = on;
    }
    owner->setStreaming(on);
  }

  void run(std::stop_token stop) {
    const PhMediaSource *seen = nullptr;
    uint64_t seenCount = 0;
    while (!stop.stop_requested()) {
      std::shared_ptr<PhMediaSource> current;
      Lens lensNow;
      {
        std::lock_guard<std::mutex> lock(mutex);
        current = source;
        lensNow = lens;
      }
      if (!current) {
        setStreaming(false);
      } else {
        // Acquire first, then compare: for a playhead, taking the frame is
        // what advances it (PhMediaSource::frameCount).
        const PhVideoFrame frame = current->acquireFrame();
        const uint64_t count = current->frameCount();
        if (current.get() != seen) {
          seen = current.get();
          seenCount = 0;
        }
        if (count != seenCount && frame.isValid()) {
          seenCount = count;
          if (auto image = imageOf(frame)) {
            PhCameraFrame sample;
            sample.stamp.sequence = count;
            if (frame.ptsSec > 0.0)
              sample.stamp.deviceTimeNs =
                  static_cast<int64_t>(frame.ptsSec * 1e9);
            sample.intrinsics = lensNow.intrinsicsFor(frame.width, frame.height);
            sample.image = std::move(image);
            color->publish(std::move(sample));
            setStreaming(true);
          }
        }
      }
      std::unique_lock<std::mutex> lock(mutex);
      wake.wait_for(lock, stop, kPollInterval, [] { return false; });
    }
    setStreaming(false);
  }
};

PhVideoCameraResource::PhVideoCameraResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->color});
}

PhVideoCameraResource::~PhVideoCameraResource() { disable(); }

PhSharedRef<PhMediaResource> PhVideoCameraResource::getVideo() const {
  return _impl->video.shared();
}

void PhVideoCameraResource::setVideo(PhSharedRef<PhMediaResource> video) {
  if (_impl->video.shared() == video.shared())
    return;
  _impl->listen(false);
  _impl->video.set(video.shared());
  if (_impl->enabled)
    _impl->listen(true);
  _impl->refreshSource(true);
  notifyPropertyChanged("video");
}

// The lens settings: plain numbers, read by the thread at each frame.
#define PH_VIDEO_CAMERA_LENS(Getter, Setter, member, name)                    \
  float PhVideoCameraResource::Getter() const {                                \
    std::lock_guard<std::mutex> lock(_impl->mutex);                            \
    return _impl->lens.member;                                                 \
  }                                                                            \
  void PhVideoCameraResource::Setter(float value) {                            \
    {                                                                          \
      std::lock_guard<std::mutex> lock(_impl->mutex);                          \
      if (_impl->lens.member == value)                                         \
        return;                                                                \
      _impl->lens.member = value;                                              \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_VIDEO_CAMERA_LENS(getHorizontalFov, setHorizontalFov, horizontalFov,
                     "horizontalFov")
PH_VIDEO_CAMERA_LENS(getFx, setFx, fx, "fx")
PH_VIDEO_CAMERA_LENS(getFy, setFy, fy, "fy")
PH_VIDEO_CAMERA_LENS(getCx, setCx, cx, "cx")
PH_VIDEO_CAMERA_LENS(getCy, setCy, cy, "cy")
PH_VIDEO_CAMERA_LENS(getK1, setK1, coeffs[0], "k1")
PH_VIDEO_CAMERA_LENS(getK2, setK2, coeffs[1], "k2")
PH_VIDEO_CAMERA_LENS(getP1, setP1, coeffs[2], "p1")
PH_VIDEO_CAMERA_LENS(getP2, setP2, coeffs[3], "p2")
PH_VIDEO_CAMERA_LENS(getK3, setK3, coeffs[4], "k3")

#undef PH_VIDEO_CAMERA_LENS

void PhVideoCameraResource::onEnable() {
  _impl->enabled = true;
  // Using the camera is using the video: it runs while this is in use.
  _impl->video.setActive(true);
  _impl->listen(true);
  _impl->refreshSource();
  _impl->start();
}

void PhVideoCameraResource::onDisable() {
  _impl->stop();
  _impl->enabled = false;
  _impl->listen(false);
  _impl->refreshSource(); // lets go of the source, closing a playhead
  _impl->video.setActive(false);
  _impl->setStreaming(false);
}

PH_REGISTRATION {
  PhType<PhVideoCameraResource>("VideoCameraResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      .property("video", &PhVideoCameraResource::getVideo,
                &PhVideoCameraResource::setVideo)
      .meta(PhMeta::Description,
            "The video input: a webcam, a stream, a capture card, a movie.")
      .property("horizontalFov", &PhVideoCameraResource::getHorizontalFov,
                &PhVideoCameraResource::setHorizontalFov)
      .meta(PhMeta::Description,
            "Horizontal field of view in degrees, from the camera's data "
            "sheet. Used when no calibration is entered.")
      .property("fx", &PhVideoCameraResource::getFx,
                &PhVideoCameraResource::setFx)
      .meta(PhMeta::Description,
            "Calibrated focal length in pixels. 0 uses the field of view.")
      .property("fy", &PhVideoCameraResource::getFy,
                &PhVideoCameraResource::setFy)
      .property("cx", &PhVideoCameraResource::getCx,
                &PhVideoCameraResource::setCx)
      .meta(PhMeta::Description,
            "Calibrated principal point in pixels. 0 is the image centre.")
      .property("cy", &PhVideoCameraResource::getCy,
                &PhVideoCameraResource::setCy)
      .property("k1", &PhVideoCameraResource::getK1,
                &PhVideoCameraResource::setK1)
      .meta(PhMeta::Description,
            "Brown-Conrady distortion (OpenCV k1 k2 p1 p2 k3).")
      .property("k2", &PhVideoCameraResource::getK2,
                &PhVideoCameraResource::setK2)
      .property("p1", &PhVideoCameraResource::getP1,
                &PhVideoCameraResource::setP1)
      .property("p2", &PhVideoCameraResource::getP2,
                &PhVideoCameraResource::setP2)
      .property("k3", &PhVideoCameraResource::getK3,
                &PhVideoCameraResource::setK3);
}
