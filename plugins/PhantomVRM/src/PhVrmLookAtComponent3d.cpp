#include "PhVrmLookAtComponent3d.hpp"

#include <reflection/PhReflection.hpp>
#include <scene/3d/PhKinematics3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhPoseOverride3d.hpp>
#include <scene/3d/components/PhHumanoidComponent3d.hpp>
#include "PhVrmComponent3d.hpp"
#include "PhVrmExpressionsComponent3d.hpp"
#include "PhVrmFace.hpp"

#include <algorithm>
#include <array>

#include <Eigen/Geometry>

struct PhVrmLookAtComponent3d::Impl {
  PhRef<PhNode3d> target;
  PhPoseOverride3d pose;
  PhVrmGaze gaze;
  bool looked = false; // this step
  PhStatus status;
};

PhVrmLookAtComponent3d::PhVrmLookAtComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhVrmLookAtComponent3d::~PhVrmLookAtComponent3d() { _impl->pose.release(); }

PhRef<PhNode3d> PhVrmLookAtComponent3d::getTarget() const {
  return _impl->target;
}

void PhVrmLookAtComponent3d::setTarget(PhRef<PhNode3d> target) {
  _impl->target = std::move(target);
  notifyPropertyChanged("target");
}

double PhVrmLookAtComponent3d::getYaw() const { return _impl->gaze.yaw; }
double PhVrmLookAtComponent3d::getPitch() const { return _impl->gaze.pitch; }

PhDiagnostic PhVrmLookAtComponent3d::getStatus() const {
  return _impl->status.get();
}

bool PhVrmLookAtComponent3d::hasLiveContent() const {
  return _impl->target.isValid();
}

void PhVrmLookAtComponent3d::lateUpdateContent() { look(); }

void PhVrmLookAtComponent3d::peelPose() {
  _impl->pose.peel();
  _impl->looked = false;
}

namespace {

Eigen::Quaterniond rotationOf(const PhKinematicPose &pose) {
  return pose.rotation.toEigen();
}

} // namespace

void PhVrmLookAtComponent3d::look() {
  Impl &impl = *_impl;
  if (impl.looked)
    return;
  impl.looked = true;
  PhNode3d *root = getNode();
  auto *expressions =
      root ? root->getComponent<PhVrmExpressionsComponent3d>() : nullptr;
  const auto letGo = [&] {
    impl.pose.release();
    impl.gaze = {};
    if (expressions)
      expressions->setLookWeights({});
  };
  auto *component = root ? root->getComponent<PhVrmComponent3d>() : nullptr;
  const auto vrm = component ? component->getVrm() : nullptr;
  auto *humanoid = root ? root->getComponent<PhHumanoidComponent3d>() : nullptr;
  if (!vrm || !humanoid) {
    letGo();
    impl.status.error("No VRM here: this goes on a VRM avatar's root.");
    return;
  }
  PhNode3d *target = impl.target.get();
  if (!target) {
    letGo();
    impl.status.info("Choose what to look at.");
    return;
  }
  const PhHumanoidFigure3d &figure = humanoid->figure();
  const auto at = [&](PhHumanoidBone bone) {
    return figure.nodes[static_cast<size_t>(bone)];
  };
  const auto restOf = [&](PhHumanoidBone bone) {
    return figure.rest[static_cast<size_t>(bone)];
  };
  PhNode3d *head = at(PhHumanoidBone::Head);
  if (!head) {
    letGo();
    impl.status.error("The avatar has no head to look from.");
    return;
  }

  // The look-at frame: the root's axes, turned as the head has turned from
  // its rest, from between the eyes.
  const PhKinematicPose headNow = phPoseInFrameOf(*root, *head);
  const Eigen::Quaterniond turned =
      rotationOf(headNow) * rotationOf(restOf(PhHumanoidBone::Head)).inverse();
  const Eigen::Vector3d eyes =
      headNow.position.toEigen() +
      rotationOf(headNow) * vrm->lookAt.offset.toEigen().cast<double>();
  const Eigen::Vector3d toTarget =
      turned.inverse() *
      (phPoseInFrameOf(*root, *target).position.toEigen() - eyes);
  impl.gaze = phVrmGazeAt(*vrm, toTarget.cast<float>());

  if (vrm->lookAt.type == PhVrmLookAt::Type::Expression) {
    impl.pose.release();
    if (expressions)
      expressions->setLookWeights(phVrmLookExpressions(vrm->lookAt, impl.gaze));
    const bool canLook = std::ranges::any_of(
        std::array{"lookLeft", "lookRight", "lookUp", "lookDown"},
        [&](const char *name) { return vrm->findExpression(name) != nullptr; });
    if (canLook)
      impl.status.ok("Looking with the look expressions.");
    else
      impl.status.warning("The avatar looks with expressions but has no "
                          "lookLeft, lookRight, lookUp or lookDown: its eyes "
                          "stay put.");
    return;
  }
  if (expressions)
    expressions->setLookWeights({});
  const PhVrmEyeTurns turns = phVrmEyeTurns(vrm->lookAt, impl.gaze);
  size_t eyesTurned = 0;
  for (const auto [bone, yaw] :
       {std::pair{PhHumanoidBone::LeftEye, turns.leftYaw},
        std::pair{PhHumanoidBone::RightEye, turns.rightYaw}}) {
    PhNode3d *eye = at(bone);
    PhNode3d *parent = eye ? eye->getParent() : nullptr;
    if (!parent)
      continue;
    // Turned in the look-at frame from where it rests, then into its
    // parent's frame as it stands now.
    const Eigen::Quaterniond inRoot =
        turned * phVrmEyeRotation(*vrm, yaw, turns.pitch).cast<double>() *
        rotationOf(restOf(bone));
    const Eigen::Quaterniond local =
        rotationOf(phPoseInFrameOf(*root, *parent)).inverse() * inRoot;
    impl.pose.under(*eye);
    impl.pose.write(*eye, PhQuaternionf(local.normalized().cast<float>()));
    ++eyesTurned;
  }
  if (eyesTurned == 0)
    impl.status.error("The avatar has no eyes to turn.");
  else
    impl.status.ok("Looking with the eyes.");
}

void PhVrmLookAtComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhVrmLookAtComponent3d::onEnabledChanged(bool enabled) {
  if (enabled)
    return;
  _impl->pose.release();
  if (auto *node = getNode())
    if (auto *expressions = node->getComponent<PhVrmExpressionsComponent3d>())
      expressions->setLookWeights({});
}

PH_REGISTRATION {
  PhType<PhVrmLookAtComponent3d>("VrmLookAtComponent3d")
      .module("VRM")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::RequiresComponents, "VrmComponent3d")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Turns a VRM avatar's eyes, or its look expressions, towards "
                 "a target as far as its look-at ranges let them.")
      .property("target", &PhVrmLookAtComponent3d::getTarget,
                &PhVrmLookAtComponent3d::setTarget)
      .meta(PhMeta::Description,
            "What the avatar looks at: a camera, a person. Empty: the eyes "
            "are left as the pose has them.")
      .readonly_property("yaw", &PhVrmLookAtComponent3d::getYaw)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Where the target is from between the eyes, towards the avatar's "
            "left.")
      .readonly_property("pitch", &PhVrmLookAtComponent3d::getPitch)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Where the target is from between the eyes, downwards.")
      .readonly_property("status", &PhVrmLookAtComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
