#include "PhExpressionsComponent3d.hpp"
#include "PhDeviceResource.hpp"
#include "PhMesh3dResource.hpp"
#include "PhMeshComponent3d.hpp"
#include "PhMorphTargetsComponent3d.hpp"
#include "PhNode3d.hpp"
#include "PhReflection.hpp"
#include "PhResourceClaim.hpp"
#include "PhSensors.hpp"
#include <algorithm>
#include <cctype>
#include <format>
#include <mutex>

namespace {

bool sameButCase(const std::string &a, const std::string &b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return std::tolower(static_cast<unsigned char>(x)) ==
                  std::tolower(static_cast<unsigned char>(y));
         });
}

} // namespace

struct PhExpressionsComponent3d::Impl {
  PhResourceClaim<PhDeviceResource> device;
  std::string sensor;
  std::map<std::string, std::string> targets;
  double weight = 1.0;
  bool driving = false; // live weights laid on the morph targets

  mutable std::mutex statusMutex;
  std::string status;
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }
};

PhExpressionsComponent3d::PhExpressionsComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhExpressionsComponent3d::~PhExpressionsComponent3d() = default;

namespace {

PhMorphTargetsComponent3d *morphsOf(PhNode3d *node) {
  return node ? node->getComponent<PhMorphTargetsComponent3d>() : nullptr;
}

} // namespace

PhSharedRef<PhDeviceResource> PhExpressionsComponent3d::getDevice() const {
  return _impl->device.shared();
}
void PhExpressionsComponent3d::setDevice(PhSharedRef<PhDeviceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device.set(device.shared());
  notifyPropertyChanged("device");
}

const std::string &PhExpressionsComponent3d::getSensor() const {
  return _impl->sensor;
}
void PhExpressionsComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhExpressionsComponent3d::getSensorListStr() const {
  auto *device = _impl->device.get();
  return device ? device->getSensorListStr(PhExpressionFrame::kKind)
                : std::string();
}

std::map<std::string, std::string>
PhExpressionsComponent3d::getTargets() const {
  return _impl->targets;
}
void PhExpressionsComponent3d::setTargets(
    const std::map<std::string, std::string> &targets) {
  _impl->targets = targets;
  notifyPropertyChanged("targets");
}

double PhExpressionsComponent3d::getWeight() const { return _impl->weight; }
void PhExpressionsComponent3d::setWeight(double weight) {
  _impl->weight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weight");
}

std::string PhExpressionsComponent3d::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

bool PhExpressionsComponent3d::hasLiveContent() const {
  return _impl->device.get() != nullptr;
}

void PhExpressionsComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhMorphTargetsComponent3d *morphs = morphsOf(getNode());
  const auto letGo = [&](std::string why) {
    if (morphs && impl.driving)
      morphs->setLiveWeights({});
    impl.driving = false;
    impl.report(std::move(why));
  };
  if (!morphs)
    return letGo("No blend shapes here: add Morph Targets beside it.");
  auto *device = impl.device.get();
  if (!device)
    return letGo("Choose a device with expressions.");
  auto sensor = device->find<PhExpressionSensor>(impl.sensor);
  auto frame = sensor ? sensor->latest() : nullptr;
  if (!frame)
    return letGo(sensor ? "Waiting for the device's expressions."
                        : "The device has no Expressions sensor.");

  // The mesh's targets, to match the expressions' names against.
  std::vector<std::string> names;
  for (const auto &[name, weight] : morphs->getWeights())
    names.push_back(name);
  std::map<std::string, double> live;
  size_t matched = 0;
  for (const auto &[expression, value] : frame->weights) {
    std::string target;
    if (const auto mapped = impl.targets.find(expression);
        mapped != impl.targets.end()) {
      if (mapped->second.empty())
        continue; // left out on purpose
      target = mapped->second;
    } else if (std::find(names.begin(), names.end(), expression) !=
               names.end()) {
      target = expression;
    } else if (const auto near = std::find_if(names.begin(), names.end(),
                                              [&](const std::string &n) {
                                                return sameButCase(n,
                                                                   expression);
                                              });
               near != names.end()) {
      target = *near;
    } else {
      continue;
    }
    live[target] =
        std::clamp(static_cast<double>(value), 0.0, 1.0) * impl.weight;
    ++matched;
  }
  morphs->setLiveWeights(std::move(live));
  impl.driving = true;
  impl.report(std::format("{} of {} expressions on blend shapes.", matched,
                          frame->weights.size()));
}

void PhExpressionsComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->device.setActive(true);
}

void PhExpressionsComponent3d::onUnload() {
  if (auto *morphs = morphsOf(getNode()); morphs && _impl->driving)
    morphs->setLiveWeights({});
  _impl->driving = false;
  _impl->device.setActive(false);
  PhComponent3d::onUnload();
}

void PhExpressionsComponent3d::onEnabledChanged(bool enabled) {
  if (enabled)
    return;
  if (auto *morphs = morphsOf(getNode()); morphs && _impl->driving)
    morphs->setLiveWeights({});
  _impl->driving = false;
}

PH_REGISTRATION {
  PhType<PhExpressionsComponent3d>("ExpressionsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Geometry")
      .type_meta(PhMeta::RequiresComponents, "MorphTargetsComponent3d")
      .type_meta(PhMeta::Unique, true)
      .property("device", &PhExpressionsComponent3d::getDevice,
                &PhExpressionsComponent3d::setDevice)
      .meta(PhMeta::Description,
            "The device whose expressions move the blend shapes: a face "
            "tracker, a VMC performer app.")
      .method("getSensorListStr", &PhExpressionsComponent3d::getSensorListStr)
      .property(
          "sensor",
          [](const PhExpressionsComponent3d &c) { return c.getSensor(); },
          [](PhExpressionsComponent3d &c, const std::string &v) {
            c.setSensor(v);
          })
      .meta("options_method", "getSensorListStr")
      .meta(PhMeta::Description,
            "The device's Expressions sensor. Empty: its first.")
      .property("targets", &PhExpressionsComponent3d::getTargets,
                &PhExpressionsComponent3d::setTargets)
      .meta(PhMeta::Description,
            "An expression's blend shape where it is not the one of the same "
            "name (case aside): \"A\" -> \"Fcl_MTH_A\". An empty target leaves "
            "the expression out.")
      .property("weight", &PhExpressionsComponent3d::getWeight,
                &PhExpressionsComponent3d::setWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description, "How much of each expression shows.")
      .readonly_property("status", &PhExpressionsComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
