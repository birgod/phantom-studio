#include "PhTrackedPoseComponent3d.hpp"
#include "PhDeviceResource.hpp"
#include "PhFrameStamp.hpp"
#include "PhNode3d.hpp"
#include "PhPoseOverride3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhScene3d.hpp"
#include "PhSensors.hpp"
#include "PhTrackingDelayResource.hpp"
#include <algorithm>
#include <format>
#include <mutex>

namespace {

constexpr double kMostDelay = 2.0;
constexpr int64_t kQuietNs = 500'000'000;
constexpr int64_t kPlateAheadNs = 1'000'000;

} // namespace

struct PhTrackedPoseComponent3d::Impl {
  PhSharedRef<PhTrackingDelayResource> delayMeter;
  PhResourceClaim<PhDeviceResource> device;
  std::string sensor;
  double delay = 0.0;
  PhPoseOverride3d pose;

  mutable std::mutex statusMutex;
  std::string status;
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }
};

PhTrackedPoseComponent3d::PhTrackedPoseComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhTrackedPoseComponent3d::~PhTrackedPoseComponent3d() = default;

PhSharedRef<PhDeviceResource> PhTrackedPoseComponent3d::getDevice() const {
  return _impl->device.shared();
}
void PhTrackedPoseComponent3d::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  notifyPropertyChanged("device");
}

const std::string &PhTrackedPoseComponent3d::getSensor() const {
  return _impl->sensor;
}
void PhTrackedPoseComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhTrackedPoseComponent3d::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(PhPoseFrame::kKind) : std::string();
}

double PhTrackedPoseComponent3d::getDelay() const { return _impl->delay; }
void PhTrackedPoseComponent3d::setDelay(double seconds) {
  seconds = std::clamp(seconds, 0.0, kMostDelay);
  if (_impl->delay == seconds)
    return;
  _impl->delay = seconds;
  notifyPropertyChanged("delay");
}

std::string PhTrackedPoseComponent3d::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

bool PhTrackedPoseComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhTrackedPoseComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *node = getNode();
  if (!node)
    return;
  auto *device = impl.device.get();
  if (!device) {
    impl.pose.release();
    return impl.report("Choose a device with a pose.");
  }
  auto sensor = device->find<PhPoseSensor>(impl.sensor);
  if (!sensor) {
    impl.pose.release();
    return impl.report("The device has no Pose sensor.");
  }
  const int64_t now = PhFrameStamp::now();
  const auto newest = sensor->latest();
  if (!newest)
    return impl.report("Waiting for the device's pose.");

  // With a plate, its frame's time; without, the newest there is unless told to
  // hang back.
  const auto *scene = dynamic_cast<const PhScene3d *>(node->getScene());
  const int64_t plateNs = scene ? scene->plateTimeNs() : 0;
  const int64_t delayNs = static_cast<int64_t>(impl.delay * 1e9);
  const int64_t readNs = plateNs ? plateNs - delayNs : now - delayNs;
  impl.pose.under(*node);
  if (plateNs || impl.delay > 0.0) {
    const auto at = phPoseAt(*sensor, readNs);
    impl.pose.write(*node, at->rotation, at->position);
  } else {
    impl.pose.write(*node, newest->rotation, newest->position);
  }
  const int64_t shortNs = readNs - newest->stamp.hostTimeNs;
  if (now - newest->stamp.hostTimeNs > kQuietNs)
    impl.report("The device has gone quiet: holding the last pose.");
  else if (plateNs && shortNs > kPlateAheadNs)
    impl.report(std::format("The picture is {:.1f} ms ahead of the tracker: "
                            "raise Delay.",
                            static_cast<double>(shortNs) * 1e-6));
  else
    impl.report("Following.");
}

void PhTrackedPoseComponent3d::peelPose() { _impl->pose.peel(); }

void PhTrackedPoseComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->device.setActive(true);
}

void PhTrackedPoseComponent3d::onUnload() {
  _impl->pose.release();
  _impl->device.setActive(false);
  PhComponent3d::onUnload();
}

void PhTrackedPoseComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PhSharedRef<PhTrackingDelayResource>
PhTrackedPoseComponent3d::getDelayMeter() const {
  return _impl->delayMeter;
}

void PhTrackedPoseComponent3d::setDelayMeter(
    PhSharedRef<PhTrackingDelayResource> meter) {
  _impl->delayMeter = std::move(meter);
  notifyPropertyChanged("delayMeter");
}

PH_REGISTRATION {
  PhType<PhTrackedPoseComponent3d>("TrackedPoseComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::ComponentCommands, "ApplyTrackingDelayCommand")
      .property("delayMeter", &PhTrackedPoseComponent3d::getDelayMeter,
                &PhTrackedPoseComponent3d::setDelayMeter)
      .meta(PhMeta::Description,
            "Where the card's Apply Measured Delay takes its answer. Nothing "
            "follows it by itself.")
      .type_meta(PhMeta::PresetCategory, "Sensor")
      .type_meta(PhMeta::Unique, true)
      .property("device", &PhTrackedPoseComponent3d::getDevice,
                &PhTrackedPoseComponent3d::setDevice)
      .meta(PhMeta::Description,
            "The tracker whose pose this node follows. The pose is the node's "
            "local one: its parent stands for the tracker's origin.")
      .method("getSensorListStr", &PhTrackedPoseComponent3d::getSensorListStr)
      .property(
          "sensor",
          [](const PhTrackedPoseComponent3d &c) { return c.getSensor(); },
          [](PhTrackedPoseComponent3d &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description, "The device's Pose sensor. Empty: its first.")
      .property("delay", &PhTrackedPoseComponent3d::getDelay,
                &PhTrackedPoseComponent3d::setDelay)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, kMostDelay)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Description,
            "How far behind now to read the tracker, in seconds -- or, in a "
            "scene with a plate, behind that frame's time: how much sooner the "
            "tracker hears of a moment than the picture of it arrives. Without "
            "a plate, 0 is the newest sample.")
      .readonly_property("status", &PhTrackedPoseComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
