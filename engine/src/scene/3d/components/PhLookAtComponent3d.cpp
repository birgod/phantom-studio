#include "scene/3d/components/PhLookAtComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <mutex>
#include <numbers>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

constexpr double kDegree = std::numbers::pi / 180.0;

Quat worldRotation(const PhNode3d *node) {
  if (!node)
    return Quat::Identity();
  return PhTransformf(node->worldMatrix())
      .rotation()
      .toEigen()
      .cast<double>()
      .normalized();
}

} // namespace

struct PhLookAtComponent3d::Impl {
  PhRef<PhNode3d> bone;
  PhRef<PhNode3d> target;
  PhVector3f axis = PhVector3f::UnitZ();
  double weight = 1.0;
  double maxAngle = 180.0;

  PhPoseOverride3d pose;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhLookAtComponent3d::PhLookAtComponent3d() : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhLookAtComponent3d::~PhLookAtComponent3d() = default;

PhRef<PhNode3d> PhLookAtComponent3d::bone() const { return _impl->bone; }
void PhLookAtComponent3d::setBone(PhRef<PhNode3d> bone) {
  _impl->pose.release();
  _impl->bone = std::move(bone);
  notifyPropertyChanged("bone");
}
PhRef<PhNode3d> PhLookAtComponent3d::target() const { return _impl->target; }
void PhLookAtComponent3d::setTarget(PhRef<PhNode3d> target) {
  _impl->target = std::move(target);
  notifyPropertyChanged("target");
}
PhVector3f PhLookAtComponent3d::axis() const { return _impl->axis; }
void PhLookAtComponent3d::setAxis(const PhVector3f &axis) {
  _impl->axis =
      axis.squaredNorm() > 0.0f ? axis.normalized() : PhVector3f::UnitZ();
  notifyPropertyChanged("axis");
}
double PhLookAtComponent3d::weight() const { return _impl->weight; }
void PhLookAtComponent3d::setWeight(double weight) {
  _impl->weight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weight");
}
double PhLookAtComponent3d::maxAngle() const { return _impl->maxAngle; }
void PhLookAtComponent3d::setMaxAngle(double degrees) {
  _impl->maxAngle = std::clamp(degrees, 0.0, 180.0);
  notifyPropertyChanged("maxAngle");
}

PhDiagnostic PhLookAtComponent3d::status() const { return _impl->status.get(); }

std::optional<PhKinematicTargetPlacement>
PhLookAtComponent3d::targetPlacement() const {
  PhNode3d *bone = _impl->bone.get() ? _impl->bone.get() : node();
  if (!bone)
    return std::nullopt;
  const Quat r = worldRotation(bone);
  PhMatrix4f world = bone->worldMatrix();
  const Vec3 out = r * _impl->axis.toEigen().cast<double>();
  world.toEigen().topRightCorner<3, 1>() += out.cast<float>();
  return PhKinematicTargetPlacement{world,
                                    bone->parent() ? bone->parent() : bone,
                                    bone->name() + " Look Target"};
}

void PhLookAtComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *bone = impl.bone.get() ? impl.bone.get() : node();
  const PhNode3d *target = impl.target.get();
  if (!bone || !target) {
    impl.pose.release();
    return impl.report(PhDiagnostic::info("Choose the target."));
  }
  const Quat under = impl.pose.under(*bone).toEigen().cast<double>();
  if (impl.weight <= 0.0)
    return impl.report(PhDiagnostic::info("Weight 0: the pose under it."));

  const Quat boneR = worldRotation(bone);
  const Vec3 from = boneR * impl.axis.toEigen().cast<double>();
  const Vec3 to = (target->worldMatrix().toEigen().topRightCorner<3, 1>() -
                   bone->worldMatrix().toEigen().topRightCorner<3, 1>())
                      .cast<double>();
  if (to.squaredNorm() < 1e-12)
    return impl.report(
        PhDiagnostic::warning("The target is where the bone is."));
  Quat turn = Quat::FromTwoVectors(from, to);
  const double angle = Eigen::AngleAxisd(turn).angle();
  const double most = impl.maxAngle * kDegree;
  const bool limited = angle > most;
  if (limited)
    turn = Quat::Identity().slerp(most / angle, turn);
  const Quat parentR = worldRotation(bone->parent());
  const Quat solved = parentR.inverse() * turn * boneR;
  impl.pose.write(
      *bone, PhQuaternionf(Eigen::Quaternionf(
                 under.slerp(impl.weight, solved).normalized().cast<float>())));
  impl.report(limited ? PhDiagnostic::info("Turned as far as maxAngle lets it.")
                      : PhDiagnostic::ok("Looking."));
}

void PhLookAtComponent3d::peelPose() { _impl->pose.peel(); }

void PhLookAtComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhLookAtComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PH_REGISTRATION {
  PhType<PhLookAtComponent3d>("LookAtComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::ComponentCommands, "CreateIkTargetCommand")
      .property("bone", &PhLookAtComponent3d::bone,
                &PhLookAtComponent3d::setBone)
      .meta(PhMeta::Description,
            "The node that turns: a head, an eye, a camera's mount. Empty: "
            "this node.")
      .property("target", &PhLookAtComponent3d::target,
                &PhLookAtComponent3d::setTarget)
      .meta(PhMeta::Description, "The node to look at.")
      .property("axis", &PhLookAtComponent3d::axis,
                &PhLookAtComponent3d::setAxis)
      .meta(PhMeta::Description,
            "The bone's own direction that is to point at the target: +Z, "
            "forward, unless its model faces another way.")
      .property("weight", &PhLookAtComponent3d::weight,
                &PhLookAtComponent3d::setWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of the turn shows over the pose under it: 0 none, 1 "
            "all of it.")
      .property("maxAngle", &PhLookAtComponent3d::maxAngle,
                &PhLookAtComponent3d::setMaxAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 180.0)
      .meta(PhMeta::Description,
            "The furthest it turns from the pose under it, in degrees: a head "
            "does not look straight behind.")
      .readonly_property("status", &PhLookAtComponent3d::status)
      .meta(PhMeta::Transient);
}
