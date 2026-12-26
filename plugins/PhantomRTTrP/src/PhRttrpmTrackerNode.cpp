#include "PhRttrpmTrackerNode.hpp"

#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include "PhRttrpmReceiverResource.hpp"

#include <algorithm>
#include <deque>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

PhVariant vector(const PhVector3f &value) {
  return PhVariant(std::make_shared<PhVector3f>(value));
}

} // namespace

struct PhRttrpmTrackerNode::Impl {
  PhRef<PhRttrpmReceiverResource> receiver;
  std::string tracker;

  std::string asked; // the one the pins are of
  bool tracked = false;
  std::optional<PhRttrpmTracked> last;
  std::vector<std::string> zones; // as the pulses have told
  // Zones it went into and out of, one a step: each has its own "zone".
  std::deque<std::pair<std::string, bool>> steps;

  void forget() {
    asked.clear();
    tracked = false;
    last.reset();
    zones.clear();
    steps.clear();
  }
  void go(std::vector<std::string> now) {
    for (const std::string &zone : zones)
      if (std::ranges::find(now, zone) == now.end())
        steps.emplace_back(zone, false);
    for (const std::string &zone : now)
      if (std::ranges::find(zones, zone) == zones.end())
        steps.emplace_back(zone, true);
    zones = std::move(now);
  }
};

PhRttrpmTrackerNode::PhRttrpmTrackerNode() : _impl(std::make_unique<Impl>()) {
  setName("RTTrPM Tracker");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("tracker", "string");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("velocity", "vec3");
  addOutput("tracked", "bool");
  addOutput("zones", "string");
  addOutput("zone", "string");
  addExecOutput("found");
  addExecOutput("lost");
  addExecOutput("entered");
  addExecOutput("left");
}

PhRttrpmTrackerNode::~PhRttrpmTrackerNode() = default;

PhRef<PhRttrpmReceiverResource> PhRttrpmTrackerNode::receiver() const {
  return _impl->receiver.shared();
}
void PhRttrpmTrackerNode::setReceiver(
    PhRef<PhRttrpmReceiverResource> receiver) {
  if (_impl->receiver.shared() == receiver.shared())
    return;
  _impl->receiver = receiver.shared();
  _impl->forget();
  notifyPropertyChanged("receiver");
}

const std::string &PhRttrpmTrackerNode::tracker() const {
  return _impl->tracker;
}
void PhRttrpmTrackerNode::setTracker(const std::string &tracker) {
  if (_impl->tracker == tracker)
    return;
  _impl->tracker = tracker;
  notifyPropertyChanged("tracker");
}
std::string PhRttrpmTrackerNode::trackerOptions() const {
  const auto *receiver = _impl->receiver.get();
  return receiver ? receiver->trackerOptions() : std::string();
}

void PhRttrpmTrackerNode::onStart() {
  PhGraphNode::onStart();
  _impl->forget();
}

bool PhRttrpmTrackerNode::needsGraphTick() const {
  return static_cast<bool>(_impl->receiver);
}

void PhRttrpmTrackerNode::process() {
  const PhVariant wired = findInput("tracker")->value();
  const std::string asked = wired.isValid() ? wired.toString() : _impl->tracker;
  const auto *receiver = _impl->receiver.get();
  const auto now = receiver ? receiver->tracker(asked) : std::nullopt;
  if (asked != _impl->asked) {
    // Another one now: where the one before was is not where this one is.
    const bool was = _impl->tracked;
    _impl->forget();
    _impl->asked = asked;
    if (was)
      trigger("lost");
  }
  const bool tracked = now && now->tracked;
  if (tracked) {
    _impl->last = now;
    _impl->go(now->zones);
  } else {
    // Nobody can say it is still in there.
    _impl->go({});
  }
  const PhRttrpmTracked shown = _impl->last.value_or(PhRttrpmTracked{});
  findOutput("position")->setValue(vector(shown.position));
  findOutput("rotation")
      ->setValue(vector(shown.rotation.toEulerYXZ() / kDegree));
  findOutput("velocity")
      ->setValue(vector(tracked ? shown.velocity : PhVector3f::Zero()));
  findOutput("tracked")->setValue(tracked);
  std::string zones;
  for (const std::string &zone : _impl->zones)
    zones += (zones.empty() ? "" : ", ") + zone;
  findOutput("zones")->setValue(zones);
  if (std::exchange(_impl->tracked, tracked) != tracked)
    trigger(tracked ? "found" : "lost");
  if (!_impl->steps.empty()) {
    const auto [zone, isIn] = _impl->steps.front();
    _impl->steps.pop_front();
    findOutput("zone")->setValue(zone);
    trigger(isIn ? "entered" : "left");
  }
}

PH_REGISTRATION {
  using T = PhRttrpmTrackerNode;
  PhType<T>("RttrpmTrackerNode")
      .module("RTTrP")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "RTTrPM Tracker")
      .typeMeta(PhMeta::Description,
                "Where one person or thing BlackTrax, or another system that "
                "speaks RTTrPM, follows is, and the zones it is in.")
      .property("receiver", &T::receiver, &T::setReceiver)
      .meta(PhMeta::Description, "The RTTrPM Receiver asset.")
      .property("tracker", &T::tracker, &T::setTracker)
      .meta(PhMeta::OptionsMethod, "trackerOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "Which one, by its name; Anna:2 is point 2 of Anna. The input of "
            "the same name takes its place.")
      .method("trackerOptions", &T::trackerOptions)
      .meta(PhMeta::ReadOnly);
}
