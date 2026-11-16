#include "scene/3d/components/PhTrackedLensComponent3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

#include <algorithm>
#include <format>
#include <mutex>
#include <optional>

namespace {

constexpr double kMostDelay = 2.0;
constexpr int64_t kQuietNs = 500'000'000;

} // namespace

struct PhTrackedLensComponent3d::Impl {
  PhRef<PhSensorSourceResource> device;
  std::string sensor;
  double delay = 0.0;
  bool driving = false;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhTrackedLensComponent3d::PhTrackedLensComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhTrackedLensComponent3d::~PhTrackedLensComponent3d() = default;

PhRef<PhSensorSourceResource> PhTrackedLensComponent3d::getDevice() const {
  return _impl->device.shared();
}
void PhTrackedLensComponent3d::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

const std::string &PhTrackedLensComponent3d::getSensor() const {
  return _impl->sensor;
}
void PhTrackedLensComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhTrackedLensComponent3d::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(PhLensEncoderFrame::kKind)
                : std::string();
}

double PhTrackedLensComponent3d::getDelay() const { return _impl->delay; }
void PhTrackedLensComponent3d::setDelay(double seconds) {
  seconds = std::clamp(seconds, 0.0, kMostDelay);
  if (_impl->delay == seconds)
    return;
  _impl->delay = seconds;
  notifyPropertyChanged("delay");
}

PhDiagnostic PhTrackedLensComponent3d::getStatus() const {
  return _impl->status.get();
}

bool PhTrackedLensComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhTrackedLensComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *node = getNode();
  auto *camera = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
  const auto letGo = [&](PhDiagnostic why) {
    if (camera && impl.driving)
      camera->clearLiveRings();
    impl.driving = false;
    impl.report(std::move(why));
  };
  if (!camera)
    return letGo(PhDiagnostic::error("No camera here: add one beside it."));
  auto *device = impl.device.get();
  if (!device)
    return letGo(PhDiagnostic::info("Choose a device with a lens encoder."));
  auto sensor = device->find<PhLensEncoderSensor>(impl.sensor);
  if (!sensor)
    return letGo(PhDiagnostic::error("The device has no LensEncoder sensor."));
  const auto newest = sensor->latest();
  if (!newest)
    return impl.report(PhDiagnostic::info("Waiting for the device's lens."));

  const int64_t now = PhFrameStamp::now();
  // With a plate, its frame's time; without, the newest there is unless told to
  // hang back.
  const auto *scene = dynamic_cast<const PhScene3d *>(node->getScene());
  const int64_t plateNs = scene ? scene->plateTimeNs() : 0;
  const int64_t delayNs = static_cast<int64_t>(impl.delay * 1e9);
  const auto at =
      plateNs || impl.delay > 0.0
          ? phLensEncoderAt(*sensor, (plateNs ? plateNs : now) - delayNs)
          : std::optional<PhLensEncoderFrame>(*newest);
  camera->setLiveRings(at->zoom, at->focus,
                       at->hasIris ? std::optional<float>(at->iris)
                                   : std::nullopt);
  impl.driving = true;
  if (!camera->getLens())
    return impl.report(PhDiagnostic::error(
        "The camera has no Lens asset to turn the rings of."));
  impl.report(now - newest->stamp.hostTimeNs > kQuietNs
                  ? PhDiagnostic::warning(
                        "The device has gone quiet: holding the last reading.")
                  : PhDiagnostic::ok(std::format("Zoom {:.3f}, focus {:.3f}.",
                                                 at->zoom, at->focus)));
}

void PhTrackedLensComponent3d::onLoad() { PhComponent3d::onLoad(); }

void PhTrackedLensComponent3d::onUnload() {
  PhNode3d *node = getNode();
  if (auto *camera = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
      camera && _impl->driving)
    camera->clearLiveRings();
  _impl->driving = false;
  PhComponent3d::onUnload();
}

void PhTrackedLensComponent3d::onEnabledChanged(bool enabled) {
  if (enabled)
    return;
  PhNode3d *node = getNode();
  if (auto *camera = node ? node->getComponent<PhCameraComponent3d>() : nullptr;
      camera && _impl->driving)
    camera->clearLiveRings();
  _impl->driving = false;
}

PH_REGISTRATION {
  PhType<PhTrackedLensComponent3d>("TrackedLensComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("device", &PhTrackedLensComponent3d::getDevice,
                &PhTrackedLensComponent3d::setDevice)
      .meta(PhMeta::Description,
            "The device whose lens encoder turns this camera's rings. The "
            "camera's own Zoom and Focus stay as they are, unread meanwhile.")
      .method("getSensorListStr", &PhTrackedLensComponent3d::getSensorListStr)
      .property(
          "sensor",
          [](const PhTrackedLensComponent3d &c) { return c.getSensor(); },
          [](PhTrackedLensComponent3d &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "The device's LensEncoder sensor. Empty: its first.")
      .property("delay", &PhTrackedLensComponent3d::getDelay,
                &PhTrackedLensComponent3d::setDelay)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, kMostDelay)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Description,
            "How far behind now to read the encoder, in seconds -- or, in a "
            "scene with a plate, behind that frame's time. A lens has its own "
            "delay, apart from the head's.")
      .readonly_property("status", &PhTrackedLensComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
