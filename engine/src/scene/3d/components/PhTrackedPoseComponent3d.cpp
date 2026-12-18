#include "scene/3d/components/PhTrackedPoseComponent3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "device/sensor/PhSensors.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/3d/PhScene3d.hpp"

#include <algorithm>
#include <format>
#include <mutex>

namespace {

constexpr double kMostDelay = 2.0;
constexpr int64_t kQuietNs = 500'000'000;
constexpr int64_t kPlateAheadNs = 1'000'000;

} // namespace

struct PhTrackedPoseComponent3d::Impl {
  PhRef<PhSensorSourceResource> device;
  std::string sensor;
  double delay = 0.0;
  PhPoseOverride3d pose;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhTrackedPoseComponent3d::PhTrackedPoseComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhTrackedPoseComponent3d::~PhTrackedPoseComponent3d() = default;

PhRef<PhSensorSourceResource> PhTrackedPoseComponent3d::device() const {
  return _impl->device.shared();
}
void PhTrackedPoseComponent3d::setDevice(PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

const std::string &PhTrackedPoseComponent3d::sensor() const {
  return _impl->sensor;
}
void PhTrackedPoseComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhTrackedPoseComponent3d::sensorOptions() const {
  auto *device = _impl->device.get();
  return device ? device->sensorOptionsOf(PhPoseFrame::kKind) : std::string();
}

double PhTrackedPoseComponent3d::delay() const { return _impl->delay; }
void PhTrackedPoseComponent3d::setDelay(double seconds) {
  seconds = std::clamp(seconds, 0.0, kMostDelay);
  if (_impl->delay == seconds)
    return;
  _impl->delay = seconds;
  notifyPropertyChanged("delay");
}

PhDiagnostic PhTrackedPoseComponent3d::status() const {
  return _impl->status.get();
}

bool PhTrackedPoseComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhTrackedPoseComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *owner = node();
  if (!owner)
    return;
  auto *device = impl.device.get();
  if (!device) {
    impl.pose.release();
    return impl.report(PhDiagnostic::info("Choose a device with a pose."));
  }
  auto sensor = device->find<PhPoseSensor>(impl.sensor);
  if (!sensor) {
    impl.pose.release();
    return impl.report(PhDiagnostic::error("The device has no Pose sensor."));
  }
  const int64_t now = PhFrameStamp::now();
  const auto newest = sensor->latest();
  if (!newest)
    return impl.report(PhDiagnostic::info("Waiting for the device's pose."));

  // With a plate, its frame's time; without, the newest there is unless told to
  // hang back.
  const auto *scene = dynamic_cast<const PhScene3d *>(owner->scene());
  const int64_t plateNs = scene ? scene->plateTimeNs() : 0;
  const int64_t delayNs = static_cast<int64_t>(impl.delay * 1e9);
  const int64_t readNs = plateNs ? plateNs - delayNs : now - delayNs;
  impl.pose.under(*owner);
  if (plateNs || impl.delay > 0.0) {
    const auto at = phPoseAt(*sensor, readNs);
    impl.pose.write(*owner, at->rotation, at->position);
  } else {
    impl.pose.write(*owner, newest->rotation, newest->position);
  }
  const int64_t shortNs = readNs - newest->stamp.hostTimeNs;
  if (now - newest->stamp.hostTimeNs > kQuietNs)
    impl.report(PhDiagnostic::warning(
        "The device has gone quiet: holding the last pose."));
  else if (plateNs && shortNs > kPlateAheadNs)
    impl.report(PhDiagnostic::warning(
        std::format("The picture is {:.1f} ms ahead of the tracker: "
                    "raise Delay.",
                    static_cast<double>(shortNs) * 1e-6)));
  else
    impl.report(PhDiagnostic::ok("Following."));
}

void PhTrackedPoseComponent3d::peelPose() { _impl->pose.peel(); }

void PhTrackedPoseComponent3d::onLoad() { PhComponent3d::onLoad(); }

void PhTrackedPoseComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhTrackedPoseComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PH_REGISTRATION {
  PhType<PhTrackedPoseComponent3d>("TrackedPoseComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .property("device", &PhTrackedPoseComponent3d::device,
                &PhTrackedPoseComponent3d::setDevice)
      .meta(PhMeta::Description,
            "The tracker whose pose this node follows. The pose is the node's "
            "local one: its parent stands for the tracker's origin.")
      .method("sensorOptions", &PhTrackedPoseComponent3d::sensorOptions)
      .property(
          "sensor",
          [](const PhTrackedPoseComponent3d &c) { return c.sensor(); },
          [](PhTrackedPoseComponent3d &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta(PhMeta::OptionsMethod, "sensorOptions")
      .meta(PhMeta::Description, "The device's Pose sensor. Empty: its first.")
      .property("delay", &PhTrackedPoseComponent3d::delay,
                &PhTrackedPoseComponent3d::setDelay)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, kMostDelay)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Description,
            "How far behind now to read the tracker, in seconds -- or, in a "
            "scene with a plate, behind that frame's time: how much sooner the "
            "tracker hears of a moment than the picture of it arrives. Without "
            "a plate, 0 is the newest sample.")
      .readonly_property("status", &PhTrackedPoseComponent3d::status)
      .meta(PhMeta::Transient, true);
}
