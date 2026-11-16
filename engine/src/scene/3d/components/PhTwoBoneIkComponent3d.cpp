#include "scene/3d/components/PhTwoBoneIkComponent3d.hpp"

#include "kinematics/PhTwoBoneIk.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <mutex>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

Vec3 worldPosition(const PhNode3d &node) {
  return node.getWorldMatrix().toEigen().topRightCorner<3, 1>().cast<double>();
}

Quat worldRotation(const PhNode3d *node) {
  if (!node)
    return Quat::Identity();
  return PhTransformf(node->getWorldMatrix())
      .rotation()
      .toEigen()
      .cast<double>()
      .normalized();
}

PhQuaternionf toFloat(const Quat &q) {
  return PhQuaternionf(Eigen::Quaternionf(q.cast<float>()));
}

// Some direction across `along`, for a limb held dead straight.
Vec3 across(const Vec3 &along) {
  const Vec3 side = along.cross(Vec3::UnitY());
  return side.squaredNorm() > 1e-12 ? side : along.cross(Vec3::UnitX());
}

} // namespace

struct PhTwoBoneIkComponent3d::Impl {
  PhRef<PhNode3d> tip;
  PhRef<PhNode3d> target;
  PhRef<PhNode3d> pole;
  double weight = 1.0;
  bool matchRotation = false;
  double maxStretch = 1.0;

  PhPoseOverride3d pose;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
  void stop(PhDiagnostic why) {
    pose.release();
    report(std::move(why));
  }
};

PhTwoBoneIkComponent3d::PhTwoBoneIkComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhTwoBoneIkComponent3d::~PhTwoBoneIkComponent3d() = default;

PhRef<PhNode3d> PhTwoBoneIkComponent3d::getTip() const { return _impl->tip; }
void PhTwoBoneIkComponent3d::setTip(PhRef<PhNode3d> tip) {
  _impl->pose.release(); // the bones it held may no longer be its
  _impl->tip = std::move(tip);
  notifyPropertyChanged("tip");
}
PhRef<PhNode3d> PhTwoBoneIkComponent3d::getTarget() const {
  return _impl->target;
}
void PhTwoBoneIkComponent3d::setTarget(PhRef<PhNode3d> target) {
  _impl->target = std::move(target);
  notifyPropertyChanged("target");
}
PhRef<PhNode3d> PhTwoBoneIkComponent3d::getPole() const { return _impl->pole; }
void PhTwoBoneIkComponent3d::setPole(PhRef<PhNode3d> pole) {
  _impl->pole = std::move(pole);
  notifyPropertyChanged("pole");
}
double PhTwoBoneIkComponent3d::getWeight() const { return _impl->weight; }
void PhTwoBoneIkComponent3d::setWeight(double weight) {
  _impl->weight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weight");
}
bool PhTwoBoneIkComponent3d::getMatchRotation() const {
  return _impl->matchRotation;
}
void PhTwoBoneIkComponent3d::setMatchRotation(bool match) {
  _impl->matchRotation = match;
  notifyPropertyChanged("matchRotation");
}

double PhTwoBoneIkComponent3d::getMaxStretch() const {
  return _impl->maxStretch;
}
void PhTwoBoneIkComponent3d::setMaxStretch(double factor) {
  _impl->maxStretch = std::clamp(factor, 1.0, 10.0);
  notifyPropertyChanged("maxStretch");
}

PhDiagnostic PhTwoBoneIkComponent3d::getStatus() const {
  return _impl->status.get();
}

std::optional<PhKinematicTargetPlacement>
PhTwoBoneIkComponent3d::targetPlacement() const {
  PhNode3d *tip = _impl->tip.get();
  PhNode3d *mid = tip ? tip->getParent() : nullptr;
  PhNode3d *root = mid ? mid->getParent() : nullptr;
  if (!root)
    return std::nullopt;
  return PhKinematicTargetPlacement{
      tip->getWorldMatrix(), root->getParent() ? root->getParent() : root,
      tip->getName() + " Target"};
}

std::optional<PhKinematicTargetPlacement>
PhTwoBoneIkComponent3d::polePlacement() const {
  PhNode3d *tip = _impl->tip.get();
  PhNode3d *mid = tip ? tip->getParent() : nullptr;
  PhNode3d *root = mid ? mid->getParent() : nullptr;
  if (!root)
    return std::nullopt;
  const Vec3 a = worldPosition(*root);
  const Vec3 b = worldPosition(*mid);
  const Vec3 c = worldPosition(*tip);
  // The way the elbow sticks out from the line shoulder to hand.
  const Vec3 line = c - a;
  Vec3 out = (b - a) -
             line * ((b - a).dot(line) / std::max(line.squaredNorm(), 1e-12));
  if (out.squaredNorm() < 1e-12)
    out = across(line);
  const Vec3 at = b + out.normalized() * std::max((b - a).norm(), 1e-3);
  PhMatrix4f world = PhMatrix4f::Identity();
  world.toEigen().topRightCorner<3, 1>() = at.cast<float>();
  return PhKinematicTargetPlacement{
      world, root->getParent() ? root->getParent() : root,
      mid->getName() + " Pole"};
}

void PhTwoBoneIkComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *tip = impl.tip.get();
  PhNode3d *mid = tip ? tip->getParent() : nullptr;
  PhNode3d *root = mid ? mid->getParent() : nullptr;
  const PhNode3d *target = impl.target.get();
  if (!root)
    return impl.stop(
        PhDiagnostic::info("Choose the tip: a node with two bones above it."));
  if (!target)
    return impl.stop(PhDiagnostic::info("Choose the target."));

  // The pose under the IK -- read with the bones back where it puts them.
  const Quat rootUnder = impl.pose.under(*root).toEigen().cast<double>();
  const Quat midUnder = impl.pose.under(*mid).toEigen().cast<double>();
  const bool stretches = impl.maxStretch > 1.0;
  const Quat tipUnder = impl.matchRotation || stretches
                            ? impl.pose.under(*tip).toEigen().cast<double>()
                            : Quat::Identity();
  if (impl.weight <= 0.0)
    return impl.report(PhDiagnostic::info("Weight 0: the pose under it."));

  const Vec3 a = worldPosition(*root);
  Vec3 b = worldPosition(*mid);
  Vec3 c = worldPosition(*tip);
  const Vec3 t = worldPosition(*target);
  // Out of reach and let to stretch: both bones grow alike, as far as
  // needed or allowed, before the solve (blended in by the weight) -- or
  // shrink alike, for a target nearer than the limb folds (closer than the
  // longer bone is longer than the other).
  double stretch = 1.0;
  if (stretches) {
    const double upper = (b - a).norm(), lower = (c - b).norm();
    const double reach = (t - a).norm();
    double wanted = 1.0;
    if (upper + lower > 1e-9 && reach > upper + lower)
      wanted = std::min(reach / (upper + lower), impl.maxStretch);
    else if (const double fold = std::abs(upper - lower);
             fold > 1e-9 && reach < fold)
      wanted = std::max(reach / fold, 1.0 / impl.maxStretch);
    stretch = 1.0 + impl.weight * (wanted - 1.0);
    b = a + (b - a) * stretch;
    c = b + (worldPosition(*tip) - worldPosition(*mid)) * stretch;
  }
  const Quat parentR = worldRotation(root->getParent());
  const Quat aR = worldRotation(root);
  const Quat bR = worldRotation(mid);

  if ((b - a).norm() < 1e-6 || (c - b).norm() < 1e-6)
    return impl.stop(PhDiagnostic::error("The bones have no length."));
  std::optional<PhVector3d> pole;
  if (const PhNode3d *poleNode = impl.pole.get())
    pole = PhVector3d(worldPosition(*poleNode));
  const PhTwoBoneIkSolution solved = phSolveTwoBoneIk(
      PhVector3d(a), PhVector3d(b), PhVector3d(c), PhQuaterniond(aR),
      PhQuaterniond(bR), PhVector3d(t), pole);
  const Quat aR1 = solved.upper.toEigen();
  const Quat bR1 = solved.lower.toEigen();

  const double w = impl.weight;
  const Quat rootSolved = parentR.inverse() * aR1;
  const Quat midSolved = aR1.inverse() * bR1;
  const Quat rootLocal = rootUnder.slerp(w, rootSolved).normalized();
  const Quat midLocal = midUnder.slerp(w, midSolved).normalized();
  impl.pose.write(*root, toFloat(rootLocal));
  if (stretches)
    // The bones' lengths are their children's offsets, scaled.
    impl.pose.write(
        *mid, toFloat(midLocal),
        PhVector3f(Eigen::Vector3f(impl.pose.underPosition(*mid).toEigen() *
                                   static_cast<float>(stretch))));
  else
    impl.pose.write(*mid, toFloat(midLocal));
  if (impl.matchRotation) {
    const Quat tipSolved = worldRotation(mid).inverse() * worldRotation(target);
    const PhQuaternionf turned =
        toFloat(tipUnder.slerp(w, tipSolved).normalized());
    if (stretches)
      impl.pose.write(
          *tip, turned,
          PhVector3f(Eigen::Vector3f(impl.pose.underPosition(*tip).toEigen() *
                                     static_cast<float>(stretch))));
    else
      impl.pose.write(*tip, turned);
  } else if (stretches) {
    impl.pose.write(
        *tip, toFloat(tipUnder),
        PhVector3f(Eigen::Vector3f(impl.pose.underPosition(*tip).toEigen() *
                                   static_cast<float>(stretch))));
  }

  const double left = (worldPosition(*tip) - t).norm();
  char text[96];
  if (left <= 1e-3)
    std::snprintf(text, sizeof text, "Reached.");
  else
    std::snprintf(text, sizeof text, "%.1f mm from the target.", left * 1000.0);
  impl.report(left <= 1e-3 ? PhDiagnostic::ok(text)
                           : PhDiagnostic::warning(text));
}

void PhTwoBoneIkComponent3d::peelPose() { _impl->pose.peel(); }

void PhTwoBoneIkComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhTwoBoneIkComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PH_REGISTRATION {
  PhType<PhTwoBoneIkComponent3d>("TwoBoneIkComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::ComponentCommands,
                 "CreateIkTargetCommand CreatePoleTargetCommand")
      .property("tip", &PhTwoBoneIkComponent3d::getTip,
                &PhTwoBoneIkComponent3d::setTip)
      .meta(PhMeta::Description,
            "The end of the limb: the hand or the foot. Its parent turns at "
            "the elbow or knee, and theirs at the shoulder or hip.")
      .property("target", &PhTwoBoneIkComponent3d::getTarget,
                &PhTwoBoneIkComponent3d::setTarget)
      .meta(PhMeta::Description, "The node the tip is put on.")
      .property("pole", &PhTwoBoneIkComponent3d::getPole,
                &PhTwoBoneIkComponent3d::setPole)
      .meta(PhMeta::Description,
            "Which way the elbow or knee points. Empty: the way the limb "
            "already bends.")
      .property("weight", &PhTwoBoneIkComponent3d::getWeight,
                &PhTwoBoneIkComponent3d::setWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of the solve shows over the pose under it (an "
            "animation's): 0 none, 1 all of it.")
      .property("matchRotation", &PhTwoBoneIkComponent3d::getMatchRotation,
                &PhTwoBoneIkComponent3d::setMatchRotation)
      .meta(
          PhMeta::Description,
          "Turn the tip as the target is turned, as well as putting it there.")
      .property("maxStretch", &PhTwoBoneIkComponent3d::getMaxStretch,
                &PhTwoBoneIkComponent3d::setMaxStretch)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 3.0)
      .meta(PhMeta::Description,
            "How long the limb may grow to reach a target out of reach, as a "
            "factor of its length -- and how short, to its inverse, for one "
            "nearer than it folds: 1 keeps it as long as it is.")
      .readonly_property("status", &PhTwoBoneIkComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
