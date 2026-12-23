#include "PhPsnNodes.hpp"

#include <graph/PhGraphPort.hpp>
#include <graph/PhNumericValue.hpp>
#include <reflection/PhReflection.hpp>
#include "PhPsnReceiverResource.hpp"
#include "PhPsnSenderResource.hpp"

#include <algorithm>
#include <numbers>
#include <optional>

namespace {

constexpr float kDegree = std::numbers::pi_v<float> / 180.0f;

PhVariant vector(const PhVector3f &value) {
  return PhVariant(std::make_shared<PhVector3f>(value));
}

std::optional<PhVector3f> threeOf(const std::optional<PhNumericValue> &value) {
  if (!value || value->count() < 3 || !value->isFinite())
    return std::nullopt;
  return PhVector3f(static_cast<float>(value->numbers[0]),
                    static_cast<float>(value->numbers[1]),
                    static_cast<float>(value->numbers[2]));
}

} // namespace

// ── PSN Tracker ────────────────────────────────────────────────────────────

struct PhPsnTrackerNode::Impl {
  PhRef<PhPsnReceiverResource> receiver;
  std::string tracker;

  std::string asked; // the tracker the pins are of
  bool tracked = false;
  std::optional<PhPsnTracked> last;

  void forget() {
    asked.clear();
    tracked = false;
    last.reset();
  }
};

PhPsnTrackerNode::PhPsnTrackerNode() : _impl(std::make_unique<Impl>()) {
  setName("PSN Tracker");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("tracker", "string");
  addOutput("position", "vec3");
  addOutput("rotation", "vec3");
  addOutput("velocity", "vec3");
  addOutput("tracked", "bool");
  addOutput("id", "number");
  addOutput("name", "string");
  addExecOutput("found");
  addExecOutput("lost");
}

PhPsnTrackerNode::~PhPsnTrackerNode() = default;

PhRef<PhPsnReceiverResource> PhPsnTrackerNode::receiver() const {
  return _impl->receiver.shared();
}
void PhPsnTrackerNode::setReceiver(PhRef<PhPsnReceiverResource> receiver) {
  if (_impl->receiver.shared() == receiver.shared())
    return;
  _impl->receiver = receiver.shared();
  _impl->forget();
  notifyPropertyChanged("receiver");
}

const std::string &PhPsnTrackerNode::tracker() const { return _impl->tracker; }
void PhPsnTrackerNode::setTracker(const std::string &tracker) {
  if (_impl->tracker == tracker)
    return;
  _impl->tracker = tracker;
  notifyPropertyChanged("tracker");
}
std::string PhPsnTrackerNode::trackerOptions() const {
  const auto *receiver = _impl->receiver.get();
  return receiver ? receiver->trackerOptions() : std::string();
}

void PhPsnTrackerNode::onStart() {
  PhGraphNode::onStart();
  _impl->forget();
}

bool PhPsnTrackerNode::needsGraphTick() const {
  return static_cast<bool>(_impl->receiver);
}

void PhPsnTrackerNode::process() {
  const PhVariant wired = findInput("tracker")->value();
  const std::string asked = wired.isValid() ? wired.toString() : _impl->tracker;
  const auto *receiver = _impl->receiver.get();
  const auto now =
      receiver ? receiver->tracker(PhPsnTrackerKey(asked)) : std::nullopt;
  if (asked != _impl->asked) {
    // Another one now: where the one before was is not where this one is.
    const bool was = _impl->tracked;
    _impl->forget();
    _impl->asked = asked;
    if (was)
      trigger("lost");
  }
  const bool tracked = now && now->tracked;
  if (tracked)
    _impl->last = now;
  const PhPsnTracked shown = _impl->last.value_or(PhPsnTracked{});
  findOutput("position")->setValue(vector(shown.position));
  findOutput("rotation")
      ->setValue(vector(shown.rotation.toEulerYXZ() / kDegree));
  findOutput("velocity")
      ->setValue(vector(tracked ? shown.velocity : PhVector3f::Zero()));
  findOutput("tracked")->setValue(tracked);
  findOutput("id")->setValue(static_cast<double>(shown.id));
  findOutput("name")->setValue(shown.name);
  if (std::exchange(_impl->tracked, tracked) != tracked)
    trigger(tracked ? "found" : "lost");
}

// ── PSN Send ───────────────────────────────────────────────────────────────

struct PhPsnSendNode::Impl {
  PhRef<PhPsnSenderResource> sender;
  int id = 1;
  std::string name;
};

PhPsnSendNode::PhPsnSendNode() : _impl(std::make_unique<Impl>()) {
  setName("PSN Send");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("position", "vec3");
  addInput("rotation", "vec3");
  addOutput("sent", "bool");
}

PhPsnSendNode::~PhPsnSendNode() { withdraw(); }

void PhPsnSendNode::withdraw() {
  if (auto *sender = _impl->sender.get())
    sender->removeTracker(this);
}

PhRef<PhPsnSenderResource> PhPsnSendNode::sender() const {
  return _impl->sender.shared();
}
void PhPsnSendNode::setSender(PhRef<PhPsnSenderResource> sender) {
  if (_impl->sender.shared() == sender.shared())
    return;
  withdraw();
  _impl->sender = sender.shared();
  notifyPropertyChanged("sender");
}

int PhPsnSendNode::trackerId() const { return _impl->id; }
void PhPsnSendNode::setTrackerId(int id) {
  id = std::clamp(id, 0, kPhPsnMostTrackerId);
  if (_impl->id == id)
    return;
  _impl->id = id;
  notifyPropertyChanged("trackerId");
}

const std::string &PhPsnSendNode::trackerName() const { return _impl->name; }
void PhPsnSendNode::setTrackerName(const std::string &name) {
  if (_impl->name == name)
    return;
  _impl->name = name;
  notifyPropertyChanged("trackerName");
}

void PhPsnSendNode::onStop() {
  withdraw();
  PhGraphNode::onStop();
}

bool PhPsnSendNode::needsGraphTick() const {
  return static_cast<bool>(_impl->sender);
}

void PhPsnSendNode::process() {
  bool sent = false;
  if (auto *sender = _impl->sender.get()) {
    const auto position =
        threeOf(PhNumericValue::from(findInput("position")->value()));
    if (position) {
      PhQuaternionf rotation = PhQuaternionf::Identity();
      const auto turn = PhNumericValue::from(findInput("rotation")->value());
      if (turn && turn->kind == PhNumericValue::Kind::Rotation &&
          turn->count() == 4)
        rotation = PhQuaternionf(static_cast<float>(turn->numbers[3]),
                                 static_cast<float>(turn->numbers[0]),
                                 static_cast<float>(turn->numbers[1]),
                                 static_cast<float>(turn->numbers[2]));
      else if (const auto angles = threeOf(turn))
        rotation = PhQuaternionf::fromEulerYXZ(*angles * kDegree);
      sent = sender->setTracker(this, _impl->id,
                                _impl->name.empty() ? name() : _impl->name,
                                *position, rotation);
    } else {
      sender->removeTracker(this);
    }
  }
  findOutput("sent")->setValue(sent);
}

PH_REGISTRATION {
  using T = PhPsnTrackerNode;
  PhType<T>("PsnTrackerNode")
      .module("PSN")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "PSN Tracker")
      .typeMeta(PhMeta::Description,
                "Where one person or thing a tracking system follows is.")
      .property("receiver", &T::receiver, &T::setReceiver)
      .meta(PhMeta::Description, "The PSN Receiver asset.")
      .property("tracker", &T::tracker, &T::setTracker)
      .meta(PhMeta::OptionsMethod, "trackerOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "Which tracker, by its number or its name. The input of the same "
            "name takes its place.")
      .method("trackerOptions", &T::trackerOptions)
      .meta(PhMeta::ReadOnly);

  using S = PhPsnSendNode;
  PhType<S>("PsnSendNode")
      .module("PSN")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "PSN Send")
      .typeMeta(PhMeta::Description,
                "Sends a position to lighting desks and other machines as a "
                "tracker.")
      .property("sender", &S::sender, &S::setSender)
      .meta(PhMeta::Description, "The PSN Sender asset that sends it.")
      .property("trackerId", &S::trackerId, &S::setTrackerId)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kPhPsnMostTrackerId)
      .meta(PhMeta::Description,
            "The number the receiving machines know it by. No two trackers of "
            "one sender may have the same.")
      .property("trackerName", &S::trackerName, &S::setTrackerName)
      .meta(PhMeta::Description,
            "The name they see beside it. Empty: this node's.");
}
