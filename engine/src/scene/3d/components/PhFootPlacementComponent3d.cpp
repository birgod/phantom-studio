#include "scene/3d/components/PhFootPlacementComponent3d.hpp"

#include "kinematics/PhTwoBoneIk.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"
#include "scene/3d/PhScene3d.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <mutex>
#include <numbers>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;
using Clock = std::chrono::steady_clock;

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

// How high above its rest a foot is lifted before it no longer tips with the
// ground under it: a foot in the air is not standing on anything.
constexpr double kLift = 0.15;

struct Leg {
  PhHumanoidBone upper, lower, foot;
  const char *name;
};
constexpr Leg kLegs[2] = {
    {PhHumanoidBone::LeftUpperLeg, PhHumanoidBone::LeftLowerLeg,
     PhHumanoidBone::LeftFoot, "left"},
    {PhHumanoidBone::RightUpperLeg, PhHumanoidBone::RightLowerLeg,
     PhHumanoidBone::RightFoot, "right"},
};

} // namespace

struct PhFootPlacementComponent3d::Impl {
  double weight = 1.0;
  double stepHeight = 0.5;
  double stepDepth = 0.5;
  bool moveHips = true;
  bool plantFeet = false;
  bool alignFeet = true;
  double maxFootAngle = 30.0;
  double smoothing = 0.08;

  PhHumanoidMap3d map;
  PhPoseOverride3d pose;

  // Where the feet and hips are on their way to, followed over time.
  double offset[2] = {0.0, 0.0};
  Quat tilt[2] = {Quat::Identity(), Quat::Identity()};
  bool settled = false;
  Clock::time_point last;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
  void stop(PhDiagnostic why) {
    pose.release();
    settled = false;
    report(std::move(why));
  }
};

PhFootPlacementComponent3d::PhFootPlacementComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhFootPlacementComponent3d::~PhFootPlacementComponent3d() = default;

double PhFootPlacementComponent3d::getWeight() const { return _impl->weight; }
void PhFootPlacementComponent3d::setWeight(double weight) {
  _impl->weight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weight");
}
double PhFootPlacementComponent3d::getStepHeight() const {
  return _impl->stepHeight;
}
void PhFootPlacementComponent3d::setStepHeight(double metres) {
  _impl->stepHeight = std::max(metres, 0.0);
  notifyPropertyChanged("stepHeight");
}
double PhFootPlacementComponent3d::getStepDepth() const {
  return _impl->stepDepth;
}
void PhFootPlacementComponent3d::setStepDepth(double metres) {
  _impl->stepDepth = std::max(metres, 0.0);
  notifyPropertyChanged("stepDepth");
}
bool PhFootPlacementComponent3d::getMoveHips() const { return _impl->moveHips; }
void PhFootPlacementComponent3d::setMoveHips(bool move) {
  _impl->moveHips = move;
  notifyPropertyChanged("moveHips");
}
bool PhFootPlacementComponent3d::getPlantFeet() const {
  return _impl->plantFeet;
}
void PhFootPlacementComponent3d::setPlantFeet(bool plant) {
  _impl->plantFeet = plant;
  notifyPropertyChanged("plantFeet");
}
bool PhFootPlacementComponent3d::getAlignFeet() const {
  return _impl->alignFeet;
}
void PhFootPlacementComponent3d::setAlignFeet(bool align) {
  _impl->alignFeet = align;
  notifyPropertyChanged("alignFeet");
}
double PhFootPlacementComponent3d::getMaxFootAngle() const {
  return _impl->maxFootAngle;
}
void PhFootPlacementComponent3d::setMaxFootAngle(double degrees) {
  _impl->maxFootAngle = std::clamp(degrees, 0.0, 89.0);
  notifyPropertyChanged("maxFootAngle");
}
double PhFootPlacementComponent3d::getSmoothing() const {
  return _impl->smoothing;
}
void PhFootPlacementComponent3d::setSmoothing(double seconds) {
  _impl->smoothing = std::max(seconds, 0.0);
  notifyPropertyChanged("smoothing");
}

PhDiagnostic PhFootPlacementComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhFootPlacementComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *root = getNode();
  auto *scene = root ? dynamic_cast<PhScene3d *>(root->getScene()) : nullptr;
  if (!scene)
    return impl.stop(PhDiagnostic::error("Not in a 3D scene."));

  const PhHumanoidFigure3d &figure = phHumanoidFigureOf(*root, impl.map);
  const auto nodeOf = [&](PhHumanoidBone bone) {
    return figure.nodes[static_cast<size_t>(bone)];
  };
  PhNode3d *hips = nodeOf(PhHumanoidBone::Hips);
  for (const Leg &leg : kLegs)
    if (!nodeOf(leg.upper) || !nodeOf(leg.lower) || !nodeOf(leg.foot))
      return impl.stop(PhDiagnostic::error(std::format(
          "No {} leg found (upper leg, lower leg, foot): name them in a "
          "Humanoid component.",
          leg.name)));
  if (!hips)
    return impl.stop(PhDiagnostic::error(
        "No hips found: name them in a Humanoid component."));

  // The pose under this one, with every bone it moves back where that puts it.
  impl.pose.under(*hips);
  for (const Leg &leg : kLegs) {
    impl.pose.under(*nodeOf(leg.upper));
    impl.pose.under(*nodeOf(leg.lower));
    impl.pose.under(*nodeOf(leg.foot));
  }
  if (impl.weight <= 0.0) {
    impl.settled = false;
    return impl.report(PhDiagnostic::info("Weight 0: the pose under it."));
  }

  // How far to go towards where the ground says this step.
  const Clock::time_point now = Clock::now();
  const double dt = std::chrono::duration<double>(now - impl.last).count();
  impl.last = now;
  const double follow = impl.settled && impl.smoothing > 0.0 && dt < 0.5
                            ? 1.0 - std::exp(-dt / impl.smoothing)
                            : 1.0;
  impl.settled = true;

  // The figure's floor: its root's y = 0.
  const Vec3 floor = worldPosition(*root);
  const Vec3 up = (worldRotation(root) * Vec3::UnitY()).normalized();
  const double maxTilt = impl.maxFootAngle * std::numbers::pi / 180.0;

  Vec3 ankle[2];
  bool grounded[2] = {false, false};
  // How far each foot is from standing on the floor at its rest height:
  // planting it closes that (not followed over time -- the pose under is
  // where the foot is now).
  double plant[2] = {0.0, 0.0};
  for (int s = 0; s < 2; ++s) {
    const Leg &leg = kLegs[s];
    ankle[s] = worldPosition(*nodeOf(leg.foot));
    const double lifted = (ankle[s] - floor).dot(up);
    const double rest =
        figure.rest[static_cast<size_t>(leg.foot)].position.toEigen().y();
    if (impl.plantFeet)
      plant[s] = rest - lifted;

    // Down from above where the foot would stand on the floor.
    const Vec3 from = ankle[s] - up * lifted + up * impl.stepHeight;
    const PhScene3d::RayHit hit = scene->castRay(
        PhVector3f(Eigen::Vector3f(from.cast<float>())),
        PhVector3f(Eigen::Vector3f(-up.cast<float>())),
        static_cast<float>(impl.stepHeight + impl.stepDepth), root);
    grounded[s] = hit.node != nullptr;
    const double ground =
        grounded[s] ? (hit.point.toEigen().cast<double>() - floor).dot(up)
                    : 0.0;
    impl.offset[s] += (ground - impl.offset[s]) * follow;

    // A planted foot lies on the slope, as far as it may tip; a lifted one
    // less the higher it is.
    Quat tilt = Quat::Identity();
    if (impl.alignFeet && grounded[s]) {
      const Vec3 normal = hit.normal.toEigen().cast<double>().normalized();
      const double angle = std::acos(std::clamp(up.dot(normal), -1.0, 1.0));
      const Vec3 axis = up.cross(normal);
      const double planted =
          impl.plantFeet ? 1.0
                         : std::clamp(1.0 - (lifted - rest) / kLift, 0.0, 1.0);
      if (axis.squaredNorm() > 1e-12)
        tilt = Quat(Eigen::AngleAxisd(std::min(angle, maxTilt) * planted,
                                      axis.normalized()));
    }
    impl.tilt[s] = impl.tilt[s].slerp(follow, tilt).normalized();
  }

  const double w = impl.weight;
  // The hips down as far as the lower foot goes (up, if both go up): the
  // other leg bends to reach its own. A planted foot in the air takes them
  // down too; one through the floor bends its knee and leaves them.
  const double drop = impl.moveHips
                          ? w * (std::min(impl.offset[0], impl.offset[1]) +
                                 std::min({plant[0], plant[1], 0.0}))
                          : 0.0;
  {
    const Vec3 to = worldPosition(*hips) + up * drop;
    const PhNode3d *parent = hips->getParent();
    const Eigen::Vector3d local =
        parent ? (parent->getWorldMatrix().toEigen().cast<double>().inverse() *
                  to.homogeneous())
                     .head<3>()
               : to;
    impl.pose.write(*hips, hips->transform().rotation(),
                    PhVector3f(Eigen::Vector3f(local.cast<float>())));
  }

  double missed = 0.0;
  for (int s = 0; s < 2; ++s) {
    const Leg &leg = kLegs[s];
    PhNode3d *upper = nodeOf(leg.upper);
    PhNode3d *lower = nodeOf(leg.lower);
    PhNode3d *foot = nodeOf(leg.foot);
    const Quat footAt = worldRotation(foot);
    const Vec3 target = ankle[s] + up * (w * (impl.offset[s] + plant[s]));
    const PhTwoBoneIkSolution solved = phSolveTwoBoneIk(
        PhVector3d(worldPosition(*upper)), PhVector3d(worldPosition(*lower)),
        PhVector3d(worldPosition(*foot)), PhQuaterniond(worldRotation(upper)),
        PhQuaterniond(worldRotation(lower)), PhVector3d(target));
    const Quat upperR = solved.upper.toEigen();
    const Quat lowerR = solved.lower.toEigen();
    impl.pose.write(
        *upper, toFloat(worldRotation(upper->getParent()).inverse() * upperR));
    impl.pose.write(*lower, toFloat(upperR.inverse() * lowerR));
    // The foot keeps the way it faced in the pose under it, tipped to the
    // ground, whatever the shin did.
    const Quat tilt = Quat::Identity().slerp(w, impl.tilt[s]);
    impl.pose.write(*foot, toFloat(lowerR.inverse() * (tilt * footAt)));
    missed = std::max(missed, (worldPosition(*foot) - target).norm());
  }

  std::string text =
      std::format("Left {:+.1f} cm, right {:+.1f} cm, hips {:+.1f} cm",
                  impl.offset[0] * 100.0, impl.offset[1] * 100.0, drop * 100.0);
  if (!grounded[0] || !grounded[1])
    text += std::format("; no ground under the {}",
                        !grounded[0] && !grounded[1] ? "feet"
                        : !grounded[0]               ? "left foot"
                                                     : "right foot");
  if (missed > 1e-3)
    text += std::format("; a foot is {:.1f} cm short", missed * 100.0);
  impl.report(grounded[0] && grounded[1] && missed <= 1e-3
                  ? PhDiagnostic::ok(text + ".")
                  : PhDiagnostic::warning(text + "."));
}

void PhFootPlacementComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->map.reset();
  _impl->settled = false;
}

void PhFootPlacementComponent3d::peelPose() { _impl->pose.peel(); }

void PhFootPlacementComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhFootPlacementComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled) {
    _impl->pose.release();
    _impl->settled = false;
  }
}

PH_REGISTRATION {
  PhType<PhFootPlacementComponent3d>("FootPlacementComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .property("weight", &PhFootPlacementComponent3d::getWeight,
                &PhFootPlacementComponent3d::setWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of it shows over the pose under it: 0 none, 1 all.")
      .property("stepHeight", &PhFootPlacementComponent3d::getStepHeight,
                &PhFootPlacementComponent3d::setStepHeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How high above the floor a foot looks for ground: the highest "
            "step it climbs (m).")
      .property("stepDepth", &PhFootPlacementComponent3d::getStepDepth,
                &PhFootPlacementComponent3d::setStepDepth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How far below the floor a foot looks for ground: the deepest "
            "step down it takes (m).")
      .property("moveHips", &PhFootPlacementComponent3d::getMoveHips,
                &PhFootPlacementComponent3d::setMoveHips)
      .meta(PhMeta::Description,
            "Lower the hips as far as the lower foot goes, so that both legs "
            "reach the ground.")
      .property("plantFeet", &PhFootPlacementComponent3d::getPlantFeet,
                &PhFootPlacementComponent3d::setPlantFeet)
      .meta(PhMeta::Description,
            "Stand each foot on the ground at its rest height whatever the "
            "pose under says: a foot in the air comes down (the hips with it), "
            "one through the floor bends the knee. For a retarget whose legs "
            "are not seen; a foot lifted on purpose comes down too.")
      .property("alignFeet", &PhFootPlacementComponent3d::getAlignFeet,
                &PhFootPlacementComponent3d::setAlignFeet)
      .meta(PhMeta::Description, "Tip a planted foot to lie on a slope.")
      .property("maxFootAngle", &PhFootPlacementComponent3d::getMaxFootAngle,
                &PhFootPlacementComponent3d::setMaxFootAngle)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 89.0)
      .meta(PhMeta::Description, "The steepest slope a foot tips to (deg).")
      .property("smoothing", &PhFootPlacementComponent3d::getSmoothing,
                &PhFootPlacementComponent3d::setSmoothing)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Description,
            "Seconds the feet and hips take to follow the ground most of the "
            "way: more is steadier on rough ground. 0: at once.")
      .readonly_property("status", &PhFootPlacementComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
