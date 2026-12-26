#include "scene/3d/components/PhFollowSplineComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/3d/components/PhSplineComponent3d.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace {

using Eigen::Matrix3f;
using Eigen::Vector3f;

// The turn that takes +Z to `front` and keeps +Y as far up as it can be.
Matrix3f facing(const Vector3f &front) {
  const Vector3f up = std::abs(front.y()) < 0.999f
                          ? Vector3f(0.0f, 1.0f, 0.0f)
                          : Vector3f(0.0f, 0.0f, -front.y());
  Matrix3f turn;
  turn.col(0) = up.cross(front).normalized();
  turn.col(1) = front.cross(turn.col(0));
  turn.col(2) = front;
  return turn;
}

// A share of the way brought between 0 and 1.
double within(double share, PhSplineEnding ending) {
  switch (ending) {
  case PhSplineEnding::Stop:
    break;
  case PhSplineEnding::Repeat:
    // The end itself is still the end.
    if (share < 0.0 || share > 1.0)
      share -= std::floor(share);
    break;
  case PhSplineEnding::Return:
    share = std::abs(share - 2.0 * std::round(share * 0.5));
    break;
  }
  return std::clamp(share, 0.0, 1.0);
}

} // namespace

struct PhFollowSplineComponent3d::Impl {
  PhRef<PhNode3d> spline;
  double position = 0.0;
  double speed = 0.0;
  PhSplineEnding ending = PhSplineEnding::Repeat;
  bool turns = true;
  PhVector3f axis = PhVector3f::UnitZ();
  PhVector3f offset{0.0f, 0.0f, 0.0f};

  double progress = 0.0;
  PhPoseOverride3d pose;
  PhStatus status;
};

PhFollowSplineComponent3d::PhFollowSplineComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}
PhFollowSplineComponent3d::~PhFollowSplineComponent3d() = default;

PhRef<PhNode3d> PhFollowSplineComponent3d::spline() const {
  return _impl->spline;
}
void PhFollowSplineComponent3d::setSpline(PhRef<PhNode3d> spline) {
  if (_impl->spline.get() == spline.get())
    return;
  _impl->spline = std::move(spline);
  notifyPropertyChanged("spline");
}
double PhFollowSplineComponent3d::position() const { return _impl->position; }
void PhFollowSplineComponent3d::setPosition(double share) {
  if (_impl->position == share)
    return;
  _impl->position = share;
  notifyPropertyChanged("position");
}
double PhFollowSplineComponent3d::speed() const { return _impl->speed; }
void PhFollowSplineComponent3d::setSpeed(double speed) {
  if (_impl->speed == speed)
    return;
  _impl->speed = speed;
  notifyPropertyChanged("speed");
}
PhSplineEnding PhFollowSplineComponent3d::ending() const {
  return _impl->ending;
}
void PhFollowSplineComponent3d::setEnding(PhSplineEnding ending) {
  if (_impl->ending == ending)
    return;
  _impl->ending = ending;
  notifyPropertyChanged("ending");
}
bool PhFollowSplineComponent3d::turns() const { return _impl->turns; }
void PhFollowSplineComponent3d::setTurns(bool turns) {
  if (_impl->turns == turns)
    return;
  _impl->turns = turns;
  notifyPropertyChanged("turn");
}
PhVector3f PhFollowSplineComponent3d::axis() const { return _impl->axis; }
void PhFollowSplineComponent3d::setAxis(const PhVector3f &axis) {
  const PhVector3f kept =
      axis.squaredNorm() > 0.0f ? axis.normalized() : PhVector3f::UnitZ();
  if (_impl->axis == kept)
    return;
  _impl->axis = kept;
  notifyPropertyChanged("axis");
}
PhVector3f PhFollowSplineComponent3d::offset() const { return _impl->offset; }
void PhFollowSplineComponent3d::setOffset(const PhVector3f &offset) {
  if (_impl->offset == offset)
    return;
  _impl->offset = offset;
  notifyPropertyChanged("offset");
}

double PhFollowSplineComponent3d::progress() const { return _impl->progress; }
PhDiagnostic PhFollowSplineComponent3d::status() const {
  return _impl->status.get();
}

bool PhFollowSplineComponent3d::hasLiveContent() const {
  return _impl->speed != 0.0 && _impl->spline.get();
}

void PhFollowSplineComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &d = *_impl;
  PhNode3d *owner = node();
  if (!owner)
    return;
  const auto leave = [&](PhDiagnostic why) {
    d.pose.release();
    d.status.report(std::move(why));
  };
  const PhNode3d *on = d.spline.get();
  if (!on)
    return leave(PhDiagnostic::info("Choose the node with the spline."));
  const PhSplineComponent3d *spline = PhSplineComponent3d::on(on);
  if (!spline)
    return leave(PhDiagnostic::warning("That node has no Spline."));
  for (const PhNode3d *above = on; above; above = above->parent())
    if (above == owner)
      return leave(PhDiagnostic::error(
          "The spline is under this node and would run away with it."));
  const auto path = spline->path();
  if (!path->isValid())
    return leave(PhDiagnostic::warning(
        "The spline has fewer than two points in different places."));

  const PhScene *scene = owner->scene();
  const double length = path->length();
  const double share =
      d.position +
      (scene && d.speed != 0.0 ? scene->contentTime() * d.speed / length : 0.0);
  const Eigen::Affine3f parent(
      owner->parent() ? owner->parent()->worldMatrix().toEigen()
                      : Eigen::Matrix4f(Eigen::Matrix4f::Identity()));
  if (!std::isfinite(share) || !d.offset.toEigen().allFinite() ||
      !d.axis.toEigen().allFinite() || parent.linear().determinant() == 0.0f)
    return leave(PhDiagnostic::warning("It is told to be nowhere."));
  d.progress = within(share, d.ending);

  const PhSplinePlace3d place =
      path->at(static_cast<float>(d.progress * length));
  Matrix3f frame;
  frame.col(0) = place.right.toEigen();
  frame.col(1) = place.up.toEigen();
  frame.col(2) = place.front.toEigen();
  const Vector3f at = parent.inverse() * Vector3f(place.position.toEigen() +
                                                  frame * d.offset.toEigen());
  PhQuaternionf rotation = d.pose.under(*owner);
  if (d.turns) {
    const Eigen::Quaternionf above =
        owner->parent() ? PhTransformf(owner->parent()->worldMatrix())
                              .rotation()
                              .toEigen()
                              .normalized()
                        : Eigen::Quaternionf::Identity();
    const Matrix3f turn = frame * facing(d.axis.toEigen()).transpose();
    rotation = PhQuaternionf(Eigen::Quaternionf(
        (above.inverse() * Eigen::Quaternionf(turn)).normalized()));
  }
  d.pose.write(*owner, rotation, PhVector3f(at));
  d.status.ok("On the spline.");
}

void PhFollowSplineComponent3d::peelPose() { _impl->pose.peel(); }

void PhFollowSplineComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhFollowSplineComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PH_REGISTRATION {
  PhEnum<PhSplineEnding>("SplineEnding")
      .module("Scene3d")
      .value("Stop", PhSplineEnding::Stop)
      .value("Repeat", PhSplineEnding::Repeat)
      .value("Return", PhSplineEnding::Return);

  using C = PhFollowSplineComponent3d;
  PhType<C>("FollowSplineComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Kinematics")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Puts its node on a Spline and takes it along: a camera on "
                "rails, a train.")
      .property("spline", &C::spline, &C::setSpline)
      .meta(PhMeta::Description, "The node with the Spline to go along.")
      .property("position", &C::position, &C::setPosition)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "How far along it is: 0 at the beginning, 1 at the end. Speed "
            "goes on from there.")
      .property("speed", &C::speed, &C::setSpeed)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "How fast it goes by itself, evenly; below 0 backwards, 0 only "
            "where Position says.")
      .property("ending", &C::ending, &C::setEnding)
      .meta(PhMeta::Description,
            "What comes after the end. Repeat: from the beginning again. "
            "Return: back the way it came, and so on.")
      .property("turn", &C::turns, &C::setTurns)
      .meta(PhMeta::Description, "It faces the way the spline goes.")
      .property("axis", &C::axis, &C::setAxis)
      .meta(PhMeta::EditorVisibleWhen, "turn")
      .meta(PhMeta::Description,
            "The node's own direction that is to go ahead: +Z, forward, "
            "unless its model faces another way.")
      .property("offset", &C::offset, &C::setOffset)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far beside it: to the right, up and ahead, as the spline "
            "goes there.")
      .readOnlyProperty("progress", &C::progress)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How far along it is now, from 0 to 1.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether it is on the spline, or why not.");
}
