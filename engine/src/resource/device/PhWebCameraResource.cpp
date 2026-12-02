#include "resource/device/PhWebCameraResource.hpp"

#include "core/PhImage.hpp"
#include "device/webcamera/PhWebCamera.hpp"
#include "device/webcamera/PhWebCameraDevices.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <mutex>
#include <numbers>

namespace {

struct Lens {
  float horizontalFov = 70.0f; // degrees
  float fx = 0.0f, fy = 0.0f, cx = 0.0f, cy = 0.0f;
  std::array<float, 8> coeffs{}; // k1 k2 p1 p2 k3, unset k4..k6

  PhCameraIntrinsics intrinsicsFor(int width, int height) const {
    PhCameraIntrinsics k;
    k.width = width;
    k.height = height;
    if (fx > 0.0f && fy > 0.0f) {
      k.fx = fx;
      k.fy = fy;
    } else {
      const float half = 0.5f * std::clamp(horizontalFov, 1.0f, 179.0f) *
                         std::numbers::pi_v<float> / 180.0f;
      k.fx = 0.5f * static_cast<float>(width) / std::tan(half);
      k.fy = k.fx; // square pixels
    }
    // The middle of the image, in whole-coordinate pixel centres.
    k.cx = cx != 0.0f ? cx : 0.5f * static_cast<float>(width - 1);
    k.cy = cy != 0.0f ? cy : 0.5f * static_cast<float>(height - 1);
    if (std::any_of(coeffs.begin(), coeffs.end(),
                    [](float c) { return c != 0.0f; })) {
      k.distortion = PhLensDistortion::BrownConrady;
      k.coeffs = coeffs;
    }
    return k;
  }
};

} // namespace

struct PhWebCameraResource::Impl {
  PhWebCameraResource *owner = nullptr;
  std::shared_ptr<PhCameraSensor> color =
      std::make_shared<PhCameraSensor>("Color");

  // The settings live here rather than in the capture: the capture is shared
  // and only exists while this is in use, but a camera can be chosen (and
  // saved) long before anything opens it.
  std::string deviceName;
  std::string formatKey;
  std::shared_ptr<PhWebCamera> webcam;
  uint64_t listener = 0;
  uint64_t stateListener = 0;

  // Read by the capture thread at each frame.
  mutable std::mutex mutex;
  Lens lens;

  void attach() {
    // Shared by device and format, so two assets naming one camera get one
    // capture rather than fighting over the device.
    webcam = PhWebCameraDevices::acquire(deviceName, formatKey);
    listener = webcam->addFrameListener(
        [this](std::shared_ptr<const PhImage> image, uint64_t timestampNs) {
          publish(std::move(image), timestampNs);
        });
    // Unplugged and plugged back in, the capture opens it again by itself:
    // this only says so.
    stateListener = webcam->addStateListener(
        [this](bool connected, const std::string &what) {
          if (connected) {
            owner->status().ok(what);
          } else if (what.empty()) {
            owner->setStreaming(false);
            owner->status().info("Looking for the camera.");
          } else {
            owner->setStreaming(false);
            owner->status().warning(what + " -- waiting for it");
          }
        });
  }

  void detach() {
    if (!webcam)
      return;
    webcam->removeFrameListener(listener);
    webcam->removeStateListener(stateListener);
    webcam.reset();
    PhWebCameraDevices::collect();
    owner->setStreaming(false);
  }

  void reattach() {
    if (!webcam)
      return;
    // Let the old capture go first: holding both would keep an exclusive
    // device open while asking for it again.
    detach();
    attach();
  }

  void publish(std::shared_ptr<const PhImage> image, uint64_t timestampNs) {
    PhCameraFrame frame;
    frame.stamp.deviceTimeNs = static_cast<int64_t>(timestampNs);
    {
      std::lock_guard<std::mutex> lock(mutex);
      frame.intrinsics = lens.intrinsicsFor(image->width(), image->height());
    }
    frame.image = std::move(image);
    color->publish(std::move(frame));
    owner->setStreaming(true);
  }
};

PhWebCameraResource::PhWebCameraResource() : _impl(std::make_shared<Impl>()) {
  _impl->owner = this;
  setSensors({_impl->color});
}

PhWebCameraResource::~PhWebCameraResource() { disable(); }

void PhWebCameraResource::setDeviceName(const std::string &name) {
  if (_impl->deviceName == name)
    return;
  _impl->deviceName = name;
  _impl->reattach();
  notifyPropertyChanged("deviceName");
}

std::string PhWebCameraResource::getDeviceName() const {
  return _impl->deviceName;
}

void PhWebCameraResource::setFormatKey(const std::string &key) {
  if (_impl->formatKey == key)
    return;
  _impl->formatKey = key;
  _impl->reattach();
  notifyPropertyChanged("formatKey");
}

std::string PhWebCameraResource::getFormatKey() const {
  return _impl->formatKey;
}

std::string PhWebCameraResource::getDeviceListStr() const {
  return PhWebCamera::listDevices();
}

std::string PhWebCameraResource::getFormatListStr() const {
  return PhWebCamera::listFormats(_impl->deviceName);
}

bool PhWebCameraResource::hasPermission() const {
  return _impl->webcam && _impl->webcam->hasPermission();
}

// The lens settings: plain numbers, read by the capture thread at each frame.
#define PH_WEBCAM_LENS(Getter, Setter, member, name)                           \
  float PhWebCameraResource::Getter() const {                                  \
    std::lock_guard<std::mutex> lock(_impl->mutex);                            \
    return _impl->lens.member;                                                 \
  }                                                                            \
  void PhWebCameraResource::Setter(float value) {                              \
    {                                                                          \
      std::lock_guard<std::mutex> lock(_impl->mutex);                          \
      if (_impl->lens.member == value)                                         \
        return;                                                                \
      _impl->lens.member = value;                                              \
    }                                                                          \
    notifyPropertyChanged(name);                                               \
  }

PH_WEBCAM_LENS(getHorizontalFov, setHorizontalFov, horizontalFov,
               "horizontalFov")
PH_WEBCAM_LENS(getFx, setFx, fx, "fx")
PH_WEBCAM_LENS(getFy, setFy, fy, "fy")
PH_WEBCAM_LENS(getCx, setCx, cx, "cx")
PH_WEBCAM_LENS(getCy, setCy, cy, "cy")
PH_WEBCAM_LENS(getK1, setK1, coeffs[0], "k1")
PH_WEBCAM_LENS(getK2, setK2, coeffs[1], "k2")
PH_WEBCAM_LENS(getP1, setP1, coeffs[2], "p1")
PH_WEBCAM_LENS(getP2, setP2, coeffs[3], "p2")
PH_WEBCAM_LENS(getK3, setK3, coeffs[4], "k3")

#undef PH_WEBCAM_LENS

PhCameraIntrinsics PhWebCameraResource::intrinsicsFor(int width,
                                                      int height) const {
  std::lock_guard<std::mutex> lock(_impl->mutex);
  return _impl->lens.intrinsicsFor(width, height);
}

void PhWebCameraResource::onEnable() { _impl->attach(); }

void PhWebCameraResource::onDisable() { _impl->detach(); }

PH_REGISTRATION {
  PhType<PhWebCameraResource>("WebCameraResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhDeviceResource>()
      .type_meta(PhMeta::Category, "Device")
      .type_meta(PhMeta::AssetIcon, "camera")
      .type_meta(PhMeta::AssetColor, "#3ec7a6")
      // A picture to preview live, and so a source for a Media Player.
      .type_meta(PhMeta::AssetPreview, "media")
      .method("getDeviceListStr", &PhWebCameraResource::getDeviceListStr)
      .method("getFormatListStr", &PhWebCameraResource::getFormatListStr)
      .property("deviceName", &PhWebCameraResource::getDeviceName,
                &PhWebCameraResource::setDeviceName)
      .meta("options_method", "getDeviceListStr")
      .meta(PhMeta::Description,
            "The camera, by the name the OS gives it. Empty is the first "
            "one connected.")
      .property("formatKey", &PhWebCameraResource::getFormatKey,
                &PhWebCameraResource::setFormatKey)
      .meta("options_method", "getFormatListStr")
      .readonly_property("hasPermission", &PhWebCameraResource::hasPermission)
      .property("horizontalFov", &PhWebCameraResource::getHorizontalFov,
                &PhWebCameraResource::setHorizontalFov)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Horizontal field of view in degrees, from the camera's data "
            "sheet. Used when no calibration is entered.")
      .property("fx", &PhWebCameraResource::getFx, &PhWebCameraResource::setFx)
      .meta(PhMeta::Description,
            "Calibrated focal length in pixels. 0 uses the field of view.")
      .property("fy", &PhWebCameraResource::getFy, &PhWebCameraResource::setFy)
      .property("cx", &PhWebCameraResource::getCx, &PhWebCameraResource::setCx)
      .meta(PhMeta::Description,
            "Calibrated principal point in pixels. 0 is the image centre.")
      .property("cy", &PhWebCameraResource::getCy, &PhWebCameraResource::setCy)
      .property("k1", &PhWebCameraResource::getK1, &PhWebCameraResource::setK1)
      .meta(PhMeta::Description,
            "Brown-Conrady distortion (OpenCV k1 k2 p1 p2 k3).")
      .property("k2", &PhWebCameraResource::getK2, &PhWebCameraResource::setK2)
      .property("p1", &PhWebCameraResource::getP1, &PhWebCameraResource::setP1)
      .property("p2", &PhWebCameraResource::getP2, &PhWebCameraResource::setP2)
      .property("k3", &PhWebCameraResource::getK3, &PhWebCameraResource::setK3);
}
