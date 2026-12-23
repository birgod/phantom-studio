#include "PhPsnTrackerComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/PhSceneMeta.hpp>
#include "PhPsnSenderResource.hpp"

#include <algorithm>
#include <format>
#include <utility>

struct PhPsnTrackerComponent3d::Impl {
  PhRef<PhPsnSenderResource> sender;
  int id = 1;
  std::string name;
  PhRef<PhNode3d> origin;
  PhStatus status;
};

PhPsnTrackerComponent3d::PhPsnTrackerComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhPsnTrackerComponent3d::~PhPsnTrackerComponent3d() { withdraw(); }

void PhPsnTrackerComponent3d::withdraw() {
  if (auto *sender = _impl->sender.get())
    sender->removeTracker(this);
}

PhRef<PhPsnSenderResource> PhPsnTrackerComponent3d::sender() const {
  return _impl->sender.shared();
}
void PhPsnTrackerComponent3d::setSender(PhRef<PhPsnSenderResource> sender) {
  if (_impl->sender.shared() == sender.shared())
    return;
  withdraw();
  _impl->sender = sender.shared();
  notifyPropertyChanged("sender");
}

int PhPsnTrackerComponent3d::trackerId() const { return _impl->id; }
void PhPsnTrackerComponent3d::setTrackerId(int id) {
  id = std::clamp(id, 0, kPhPsnMostTrackerId);
  if (_impl->id == id)
    return;
  _impl->id = id;
  notifyPropertyChanged("trackerId");
}

const std::string &PhPsnTrackerComponent3d::trackerName() const {
  return _impl->name;
}
void PhPsnTrackerComponent3d::setTrackerName(const std::string &name) {
  if (_impl->name == name)
    return;
  _impl->name = name;
  notifyPropertyChanged("trackerName");
}

PhRef<PhNode3d> PhPsnTrackerComponent3d::origin() const {
  return _impl->origin;
}
void PhPsnTrackerComponent3d::setOrigin(PhRef<PhNode3d> origin) {
  _impl->origin = std::move(origin);
  notifyPropertyChanged("origin");
}

PhDiagnostic PhPsnTrackerComponent3d::status() const {
  return _impl->status.get();
}

bool PhPsnTrackerComponent3d::hasLiveContent() const {
  return _impl->sender.get() != nullptr;
}

void PhPsnTrackerComponent3d::lateUpdateContent() {
  const PhNode3d *owner = node();
  if (!owner)
    return;
  auto *sender = _impl->sender.get();
  if (!sender) {
    _impl->status.report(
        PhDiagnostic::info("Choose the PSN Sender to send with."));
    return;
  }

  PhMatrix4f pose = owner->worldMatrix();
  if (const PhNode3d *origin = _impl->origin.get();
      origin && origin->scene() == owner->scene())
    pose = origin->worldMatrix().inverse() * pose;
  // The turn alone: a scaled node still faces where it faces.
  PhMatrix3f turn;
  for (int column = 0; column < 3; ++column) {
    const PhVector3f axis(pose(0, column), pose(1, column), pose(2, column));
    const float length = axis.norm();
    for (int row = 0; row < 3; ++row)
      turn(row, column) = length > 0.0f ? axis[row] / length : 0.0f;
  }
  const std::string &name = _impl->name.empty() ? owner->name() : _impl->name;
  if (sender->setTracker(this, _impl->id, name,
                         PhVector3f(pose(0, 3), pose(1, 3), pose(2, 3)),
                         PhQuaternionf(turn)))
    _impl->status.report(PhDiagnostic::ok(
        std::format("Tracker {}, '{}', of {}.", _impl->id, name,
                    sender->name().empty() ? "the sender" : sender->name())));
  else
    _impl->status.report(PhDiagnostic::warning(
        std::format("Not sent: another is tracker {} already.", _impl->id)));
}

void PhPsnTrackerComponent3d::onActiveInHierarchyChanged(bool active) {
  PhComponent3d::onActiveInHierarchyChanged(active);
  if (active)
    return;
  withdraw();
  _impl->status.report(PhDiagnostic::notInUse());
}

void PhPsnTrackerComponent3d::onUnload() {
  withdraw();
  _impl->status.report(PhDiagnostic::notInUse());
  PhComponent3d::onUnload();
}

PH_REGISTRATION {
  using C = PhPsnTrackerComponent3d;
  PhType<C>("PsnTrackerComponent3d")
      .module("PSN")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::Label, "PSN Tracker")
      .typeMeta(PhMeta::PresetCategory, "Output")
      .property("sender", &C::sender, &C::setSender)
      .meta(PhMeta::Description, "The PSN Sender asset that sends it.")
      .property("trackerId", &C::trackerId, &C::setTrackerId)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kPhPsnMostTrackerId)
      .meta(PhMeta::Description,
            "The number the receiving machines know it by. No two trackers of "
            "one sender may have the same.")
      .property("trackerName", &C::trackerName, &C::setTrackerName)
      .meta(PhMeta::Description,
            "The name they see beside it. Empty: this node's.")
      .property("origin", &C::origin, &C::setOrigin)
      .meta(PhMeta::Description,
            "The stage's zero: the place is sent from this node. None: from "
            "the world.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient);
}
