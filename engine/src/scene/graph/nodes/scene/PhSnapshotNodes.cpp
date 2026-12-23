#include "scene/graph/nodes/scene/PhSnapshotNodes.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/PhGraphTriggerState.hpp"
#include "graph/PhGraphValue.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/control/PhSnapshotsResource.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <stdexcept>

namespace {

PhSnapshotsResource &chosen(const std::shared_ptr<PhSnapshotsResource> &asset) {
  if (!asset)
    throw std::invalid_argument("no snapshots: choose a Snapshots asset");
  return *asset;
}

// The name on the pin, if there is one, or the one that was chosen.
std::string nameFor(const PhGraphPort &pin, const std::string &snapshot) {
  const std::string name = phValueText(pin.value());
  return name.empty() ? snapshot : name;
}

} // namespace

// --- Recall Snapshot ---------------------------------------------------------

struct PhRecallSnapshotNode::Impl {
  using Clock = std::chrono::steady_clock;

  PhRef<PhSnapshotsResource> snapshots;
  std::string snapshot;
  double duration = 0.0;
  PhTweenEasing easing = PhTweenEasing::SmoothStep;

  PhGraphTriggerState trigger;
  std::string error;
  std::optional<Clock::time_point> end;
};

PhRecallSnapshotNode::PhRecallSnapshotNode() : _impl(std::make_unique<Impl>()) {
  setName("Recall Snapshot");
  // Every frame, as Set Variable is.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("trigger");
  addInput("name", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhRecallSnapshotNode::~PhRecallSnapshotNode() = default;

PhRef<PhSnapshotsResource> PhRecallSnapshotNode::snapshots() const {
  return _impl->snapshots.shared();
}
void PhRecallSnapshotNode::setSnapshots(PhRef<PhSnapshotsResource> snapshots) {
  if (_impl->snapshots.shared() == snapshots.shared())
    return;
  _impl->snapshots = snapshots.shared();
  notifyPropertyChanged("snapshots");
}

const std::string &PhRecallSnapshotNode::snapshot() const {
  return _impl->snapshot;
}
void PhRecallSnapshotNode::setSnapshot(const std::string &name) {
  if (_impl->snapshot == name)
    return;
  _impl->snapshot = name;
  notifyPropertyChanged("snapshot");
}
std::string PhRecallSnapshotNode::snapshotOptions() const {
  const auto snapshots = _impl->snapshots.shared();
  return snapshots ? snapshots->nameOptions() : std::string();
}

double PhRecallSnapshotNode::duration() const { return _impl->duration; }
void PhRecallSnapshotNode::setDuration(double seconds) {
  seconds = std::max(0.0, seconds);
  if (_impl->duration == seconds)
    return;
  _impl->duration = seconds;
  notifyPropertyChanged("duration");
}

PhTweenEasing PhRecallSnapshotNode::easing() const { return _impl->easing; }
void PhRecallSnapshotNode::setEasing(PhTweenEasing easing) {
  if (_impl->easing == easing)
    return;
  _impl->easing = easing;
  notifyPropertyChanged("easing");
}

void PhRecallSnapshotNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->error.clear();
  _impl->end.reset();
}

void PhRecallSnapshotNode::onStop() {
  _impl->end.reset();
  PhGraphNode::onStop();
}

bool PhRecallSnapshotNode::needsGraphTick() const {
  return _impl->end.has_value();
}

std::string PhRecallSnapshotNode::failureMessage() const {
  return _impl->error;
}

void PhRecallSnapshotNode::process() {
  bool failed = false;
  if (_impl->trigger.detect(findInput("trigger")->value())) {
    _impl->error.clear();
    try {
      chosen(_impl->snapshots.shared())
          .recall(nameFor(*findInput("name"), _impl->snapshot), _impl->duration,
                  _impl->easing);
      _impl->end = Impl::Clock::now() +
                   std::chrono::duration_cast<Impl::Clock::duration>(
                       std::chrono::duration<double>(_impl->duration));
    } catch (const std::invalid_argument &e) {
      _impl->error = e.what();
      failed = true;
    }
  }
  findOutput("error")->setValue(PhVariant(_impl->error));
  if (failed)
    trigger("failed");
  if (_impl->end && Impl::Clock::now() >= *_impl->end) {
    _impl->end.reset();
    trigger("done");
  }
}

// --- Store Snapshot ----------------------------------------------------------

struct PhStoreSnapshotNode::Impl {
  PhRef<PhSnapshotsResource> snapshots;
  std::string snapshot;
  PhGraphTriggerState trigger;
  std::string error;
};

PhStoreSnapshotNode::PhStoreSnapshotNode() : _impl(std::make_unique<Impl>()) {
  setName("Store Snapshot");
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("name", "string");
  addOutput("error", "string");
  addExecOutput("done");
  addExecOutput("failed");
}

PhStoreSnapshotNode::~PhStoreSnapshotNode() = default;

PhRef<PhSnapshotsResource> PhStoreSnapshotNode::snapshots() const {
  return _impl->snapshots.shared();
}
void PhStoreSnapshotNode::setSnapshots(PhRef<PhSnapshotsResource> snapshots) {
  if (_impl->snapshots.shared() == snapshots.shared())
    return;
  _impl->snapshots = snapshots.shared();
  notifyPropertyChanged("snapshots");
}

const std::string &PhStoreSnapshotNode::snapshot() const {
  return _impl->snapshot;
}
void PhStoreSnapshotNode::setSnapshot(const std::string &name) {
  if (_impl->snapshot == name)
    return;
  _impl->snapshot = name;
  notifyPropertyChanged("snapshot");
}
std::string PhStoreSnapshotNode::snapshotOptions() const {
  const auto snapshots = _impl->snapshots.shared();
  return snapshots ? snapshots->nameOptions() : std::string();
}

void PhStoreSnapshotNode::onStart() {
  PhGraphNode::onStart();
  _impl->trigger.reset();
  _impl->error.clear();
}

std::string PhStoreSnapshotNode::failureMessage() const { return _impl->error; }

void PhStoreSnapshotNode::process() {
  if (!_impl->trigger.detect(findInput("trigger")->value()))
    return;
  _impl->error.clear();
  try {
    PhSnapshotsResource &snapshots = chosen(_impl->snapshots.shared());
    if (!snapshots.storeFrom(nameFor(*findInput("name"), _impl->snapshot),
                             graph()))
      _impl->error = snapshots.status().message;
  } catch (const std::invalid_argument &e) {
    _impl->error = e.what();
  }
  findOutput("error")->setValue(PhVariant(_impl->error));
  trigger(_impl->error.empty() ? "done" : "failed");
}

// --- Morph Snapshots ---------------------------------------------------------

struct PhMorphSnapshotsNode::Impl {
  PhRef<PhSnapshotsResource> snapshots;
  std::optional<double> last;
  std::string error;
};

PhMorphSnapshotsNode::PhMorphSnapshotsNode() : _impl(std::make_unique<Impl>()) {
  setName("Morph Snapshots");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("position", "number");
  addOutput("error", "string");
}

PhMorphSnapshotsNode::~PhMorphSnapshotsNode() = default;

PhRef<PhSnapshotsResource> PhMorphSnapshotsNode::snapshots() const {
  return _impl->snapshots.shared();
}
void PhMorphSnapshotsNode::setSnapshots(PhRef<PhSnapshotsResource> snapshots) {
  if (_impl->snapshots.shared() == snapshots.shared())
    return;
  _impl->snapshots = snapshots.shared();
  _impl->last.reset();
  notifyPropertyChanged("snapshots");
}

void PhMorphSnapshotsNode::onStart() {
  PhGraphNode::onStart();
  _impl->last.reset();
  _impl->error.clear();
}

std::string PhMorphSnapshotsNode::failureMessage() const {
  return _impl->error;
}

void PhMorphSnapshotsNode::process() {
  const PhVariant &position = findInput("position")->value();
  // Nothing has said where yet.
  if (!position.isNumeric() || _impl->last == position.toReal())
    return;
  _impl->last = position.toReal();
  _impl->error.clear();
  try {
    chosen(_impl->snapshots.shared()).morph(*_impl->last);
  } catch (const std::invalid_argument &e) {
    _impl->error = e.what();
    _impl->last.reset();
  }
  findOutput("error")->setValue(PhVariant(_impl->error));
}

PH_REGISTRATION {
  PhType<PhRecallSnapshotNode>("RecallSnapshotNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Brings a snapshot of a Snapshots asset back when triggered, "
                "at once or over a time, in every scene it reaches into.")
      .property("snapshots", &PhRecallSnapshotNode::snapshots,
                &PhRecallSnapshotNode::setSnapshots)
      .meta(PhMeta::Description, "The Snapshots asset it is in.")
      .property("snapshot", &PhRecallSnapshotNode::snapshot,
                &PhRecallSnapshotNode::setSnapshot)
      .meta(PhMeta::OptionsMethod, "snapshotOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, "Which one, unless the name pin says.")
      .method("snapshotOptions", &PhRecallSnapshotNode::snapshotOptions)
      .meta(PhMeta::ReadOnly)
      .property("duration", &PhRecallSnapshotNode::duration,
                &PhRecallSnapshotNode::setDuration)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "How long it takes to get there. What has nothing in between, a "
            "text or a choice, is there at once.")
      .property("easing", &PhRecallSnapshotNode::easing,
                &PhRecallSnapshotNode::setEasing);

  PhType<PhStoreSnapshotNode>("StoreSnapshotNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Stores how everything a Snapshots asset remembers is now, "
                "when triggered, in place of the snapshot of that name.")
      .property("snapshots", &PhStoreSnapshotNode::snapshots,
                &PhStoreSnapshotNode::setSnapshots)
      .meta(PhMeta::Description, "The Snapshots asset it goes into.")
      .property("snapshot", &PhStoreSnapshotNode::snapshot,
                &PhStoreSnapshotNode::setSnapshot)
      .meta(PhMeta::OptionsMethod, "snapshotOptions")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The name it is stored under, unless the name pin says.")
      .method("snapshotOptions", &PhStoreSnapshotNode::snapshotOptions)
      .meta(PhMeta::ReadOnly);

  PhType<PhMorphSnapshotsNode>("MorphSnapshotsNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Scene")
      .typeMeta(PhMeta::Description,
                "Goes between the snapshots of a Snapshots asset by their "
                "order: position 0 is the first, 1.5 halfway from the second "
                "to the third.")
      .property("snapshots", &PhMorphSnapshotsNode::snapshots,
                &PhMorphSnapshotsNode::setSnapshots)
      .meta(PhMeta::Description, "The Snapshots asset they are in.");
}
