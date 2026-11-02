#include "PhFullBodyIkComponent3d.hpp"
#include "PhEngine.hpp"
#include "PhHumanoid3d.hpp"
#include "PhKinematicsServer.hpp"
#include "PhNode3d.hpp"
#include "PhPoseOverride3d.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <array>
#include <format>
#include <mutex>

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;
using Bone = PhHumanoidBone;

constexpr size_t kEffectors = static_cast<size_t>(PhFullBodyEffector::Count);
constexpr std::array<Bone, kEffectors> kEffectorBones = {
    Bone::Hips,     Bone::Head,     Bone::LeftHand,
    Bone::RightHand, Bone::LeftFoot, Bone::RightFoot};
constexpr std::array<const char *, kEffectors> kEffectorNames = {
    "Hips", "Head", "Left Hand", "Right Hand", "Left Foot", "Right Foot"};

size_t index(Bone b) { return static_cast<size_t>(b); }

// A node's frame in `root`'s, without scale: the frame the solve works in.
PhKinematicPose frameIn(const PhNode3d &node, const Eigen::Matrix4d &rootInverse) {
  const Eigen::Matrix4d m =
      rootInverse * node.getWorldMatrix().toEigen().cast<double>();
  Eigen::Matrix3d r = m.topLeftCorner<3, 3>();
  for (int c = 0; c < 3; ++c)
    if (r.col(c).squaredNorm() > 1e-24)
      r.col(c).normalize();
  return {PhVector3d(Vec3(m.topRightCorner<3, 1>())),
          PhQuaterniond(Quat(r).normalized())};
}

// How far a bone swings and twists (about its length) from the pose under
// it, and how much moving it costs against the others: the trunk turns a
// little at each joint and readily nowhere, a shoulder blade less, the limbs
// as far as they go; an upper arm swings freely and twists a little.
struct BoneLimit {
  double swing = 0.0; // radians; 0, freely
  double twist = 0.0;
  double weight = 1.0;
};
BoneLimit limitOf(Bone b) {
  switch (b) {
  case Bone::Hips:
    return {0.8, 0.6, 2.0};
  case Bone::Spine:
  case Bone::Chest:
  case Bone::UpperChest:
    return {0.6, 0.35, 1.5};
  case Bone::Neck:
    return {0.6, 0.6, 1.5};
  case Bone::Head:
    return {0.9, 0.8, 1.0};
  case Bone::LeftShoulder:
  case Bone::RightShoulder:
    return {0.3, 0.2, 2.0};
  case Bone::LeftUpperArm:
  case Bone::RightUpperArm:
    return {0.0, 1.3, 1.0};
  case Bone::LeftHand:
  case Bone::RightHand:
    return {1.3, 1.6, 1.0};
  case Bone::LeftUpperLeg:
  case Bone::RightUpperLeg:
    return {1.8, 0.7, 1.0};
  case Bone::LeftFoot:
  case Bone::RightFoot:
    return {1.2, 0.4, 1.0};
  default:
    return {};
  }
}

bool isElbow(Bone b) {
  return b == Bone::LeftLowerArm || b == Bone::RightLowerArm;
}
bool isKnee(Bone b) {
  return b == Bone::LeftLowerLeg || b == Bone::RightLowerLeg;
}

constexpr double kMostBend = 2.7; // radians from straight: about 155 degrees

} // namespace

struct PhFullBodyIkComponent3d::Impl {
  std::array<PhRef<PhNode3d>, kEffectors> targets;
  double weight = 1.0;
  bool matchRotation = false;
  bool pinFeet = true;
  bool moveHips = true;
  std::string provider;

  PhHumanoidMap3d map;
  PhPoseOverride3d pose;

  mutable std::mutex statusMutex;
  std::string status;
  void report(std::string text) {
    std::lock_guard lock(statusMutex);
    status = std::move(text);
  }
  void stop(std::string why) {
    pose.release();
    report(std::move(why));
  }

  void solve(PhNode3d &root);
};

void PhFullBodyIkComponent3d::Impl::solve(PhNode3d &root) {
  const PhHumanoidFigure3d &figure = phHumanoidFigureOf(root, map);
  const PhHumanoidNodes3d &nodes = figure.nodes;
  if (!nodes[index(Bone::Hips)])
    return stop("No hips found under this node: name them in a Humanoid "
                "component.");

  // What is held: every effector with a target, and the feet with none when
  // they are pinned.
  struct Goal {
    Bone bone;
    PhNode3d *target = nullptr; // null: held where it stands
  };
  std::vector<Goal> goals;
  bool anyTarget = false;
  for (size_t e = 0; e < kEffectors; ++e) {
    const Bone bone = kEffectorBones[e];
    if (!nodes[index(bone)])
      continue;
    if (PhNode3d *target = targets[e].get()) {
      goals.push_back({bone, target});
      anyTarget = true;
    } else if (pinFeet && (bone == Bone::LeftFoot || bone == Bone::RightFoot))
      goals.push_back({bone, nullptr});
  }
  if (!anyTarget)
    return stop("Choose a target for a hand, a foot, the head or the hips.");

  // The bones between the hips and what is held, read as the pose under.
  // And for each, the next bone down the first chain through it: its length
  // runs that way (the head's chain comes before the hands', so the trunk's
  // runs up the neck).
  std::array<bool, kPhHumanoidBoneCount> inPlay{};
  std::array<int, kPhHumanoidBoneCount> next;
  next.fill(-1);
  for (const Goal &goal : goals) {
    int below = -1;
    for (Bone b = goal.bone; b != Bone::Count; b = phHumanoidParent(b))
      if (nodes[index(b)]) {
        inPlay[index(b)] = true;
        if (next[index(b)] < 0)
          next[index(b)] = below;
        below = static_cast<int>(index(b));
      }
  }
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (inPlay[b])
      pose.under(*nodes[b]);
  if (weight <= 0.0)
    return report("Weight 0: the pose under it.");

  const Eigen::Matrix4d rootInverse =
      root.getWorldMatrix().toEigen().cast<double>().inverse();
  std::array<PhKinematicPose, kPhHumanoidBoneCount> at{};
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (inPlay[b])
      at[b] = frameIn(*nodes[b], rootInverse);

  // Which way the figure faces now: its rest's, turned as its hips are.
  const auto &rest = figure.rest;
  Vec3 rightward = rest[index(Bone::RightUpperLeg)].position.toEigen() -
                   rest[index(Bone::LeftUpperLeg)].position.toEigen();
  if (rightward.squaredNorm() < 1e-12)
    rightward = rest[index(Bone::RightUpperArm)].position.toEigen() -
                rest[index(Bone::LeftUpperArm)].position.toEigen();
  if (rightward.squaredNorm() < 1e-12)
    rightward = -Vec3::UnitX();
  const Quat hipsTurn = at[index(Bone::Hips)].rotation.toEigen() *
                        rest[index(Bone::Hips)].rotation.toEigen().inverse();
  const Vec3 right = hipsTurn * rightward.normalized();
  const Vec3 up = hipsTurn * Vec3::UnitY();
  const Vec3 forward = right.cross(up);

  // The model: the hips free to go and turn, then a joint at each bone in
  // play, its zero the pose under it.
  PhKinematicModel model;
  std::array<int, kPhHumanoidBoneCount> link;
  link.fill(-1);
  int base = -1;
  if (moveHips)
    for (int k = 0; k < 3; ++k) {
      PhKinematicJoint slide;
      slide.name = std::string("hips.") + "xyz"[k];
      slide.type = PhKinematicJointType::Prismatic;
      slide.parent = base;
      slide.axis = PhVector3d(Vec3(Vec3::Unit(k)));
      slide.weight = 3.0;
      base = static_cast<int>(model.joints.size());
      model.joints.push_back(std::move(slide));
    }
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    if (!inPlay[i])
      continue;
    const Bone b = static_cast<Bone>(i);
    Bone parentBone = Bone::Count;
    for (Bone p = phHumanoidParent(b); p != Bone::Count; p = phHumanoidParent(p))
      if (link[index(p)] >= 0) {
        parentBone = p;
        break;
      }
    PhKinematicJoint joint;
    joint.name = std::string(phHumanoidBoneName(b));
    joint.link = nodes[i]->getName();
    joint.parent = parentBone == Bone::Count ? base : link[index(parentBone)];
    const PhKinematicPose parentFrame = parentBone == Bone::Count
                                            ? PhKinematicPose{}
                                            : at[index(parentBone)];
    joint.origin = parentFrame.inverse() * at[i];
    const BoneLimit limit = limitOf(b);
    joint.type = PhKinematicJointType::Ball;
    joint.upper = limit.swing;
    joint.twist = limit.twist;
    joint.weight = limit.weight;
    // Its length: to the next bone down, or on from its parent at the ends;
    // the hips', up.
    Vec3 length = up;
    if (next[i] >= 0)
      length = at[next[i]].position.toEigen() - at[i].position.toEigen();
    else if (b != Bone::Hips)
      length = at[i].position.toEigen() - parentFrame.position.toEigen();
    if (length.squaredNorm() < 1e-12)
      length = up;
    joint.axis = PhVector3d(
        Vec3(at[i].rotation.toEigen().inverse() * length.normalized()));

    if (isElbow(b) || isKnee(b)) {
      // A hinge, bending in the plane it bends in -- straight, as such a
      // joint bends: a knee forwards, an elbow back, down and a little out.
      const Bone child = static_cast<Bone>(i + 1); // the hand or the foot
      const Vec3 a = parentFrame.position.toEigen();
      const Vec3 mid = at[i].position.toEigen();
      const Vec3 end = inPlay[index(child)] ? at[index(child)].position.toEigen()
                                            : Vec3(mid + (mid - a));
      const Vec3 u = mid - a, v = end - mid;
      const bool left = b == Bone::LeftLowerArm || b == Bone::LeftLowerLeg;
      const Vec3 hint =
          isKnee(b) ? forward : Vec3(-forward - up + 0.5 * (left ? -right : right));
      Vec3 natural = hint.cross(u);
      if (natural.squaredNorm() < 1e-12)
        natural = right;
      natural.normalize();
      const Vec3 n = u.cross(v);
      const double angle = std::atan2(n.norm(), u.dot(v));
      Vec3 axis = natural;
      double bend = 0.0;
      if (n.norm() > std::sin(0.08) * u.norm() * v.norm()) {
        const double side = n.dot(natural) >= 0.0 ? 1.0 : -1.0;
        axis = side * n.normalized();
        bend = side * angle;
      }
      joint.type = PhKinematicJointType::Revolute;
      joint.axis =
          PhVector3d(Vec3(at[i].rotation.toEigen().inverse() * axis).normalized());
      joint.lower = -bend;
      joint.upper = kMostBend - bend;
      joint.weight = 1.0;
    }
    link[i] = static_cast<int>(model.joints.size());
    model.joints.push_back(std::move(joint));
  }

  PhIkRequest request;
  request.restarts = 0; // from the pose under, or not at all
  request.maxIterations = 100;
  for (const Goal &goal : goals) {
    PhIkTarget target;
    target.link = link[index(goal.bone)];
    const PhKinematicPose where =
        goal.target ? frameIn(*goal.target, rootInverse) : at[index(goal.bone)];
    target.position = where.position;
    target.rotation = where.rotation;
    target.rotationWeight = !goal.target || matchRotation ? 1.0 : 0.0;
    request.targets.push_back(target);
  }

  auto *server = PhEngine::getInstance().getSubsystem<PhKinematicsServer>();
  auto solver = server ? server->createSolver(model, provider)
                       : phCreateDlsKinematicsProvider()->createSolver(model);
  if (!solver)
    return stop(std::format("The solver \"{}\" cannot solve the figure.",
                            provider));
  const PhIkResult result = solver->solve(request);
  const std::vector<PhKinematicPose> frames = model.forward(result.coordinates);

  // Parents first, each bone turned as solved in the frame its parent now
  // has; the hips moved too.
  const double w = weight;
  for (size_t i = 0; i < kPhHumanoidBoneCount; ++i) {
    if (link[i] < 0)
      continue;
    PhNode3d *node = nodes[i];
    const PhKinematicPose &solved = frames[link[i]];
    const PhKinematicPose parentNow =
        node->getParent() && node->getParent() != &root
            ? frameIn(*node->getParent(), rootInverse)
            : PhKinematicPose{};
    const Quat local =
        parentNow.rotation.toEigen().inverse() * solved.rotation.toEigen();
    const Quat under = node->transform().rotation().toEigen().cast<double>();
    const PhQuaternionf rotation(
        Eigen::Quaternionf(under.slerp(w, local).normalized().cast<float>()));
    if (static_cast<Bone>(i) == Bone::Hips && moveHips) {
      // In the parent's own space, scale and all.
      const Eigen::Matrix4d parentMatrix =
          node->getParent() && node->getParent() != &root
              ? Eigen::Matrix4d(rootInverse * node->getParent()
                                                  ->getWorldMatrix()
                                                  .toEigen()
                                                  .cast<double>())
              : Eigen::Matrix4d::Identity();
      const Eigen::Vector4d p =
          parentMatrix.inverse() * solved.position.toEigen().homogeneous();
      const Eigen::Vector3f was = node->transform().position().toEigen();
      const Eigen::Vector3f to = p.head<3>().cast<float>();
      pose.write(*node, rotation,
                 PhVector3f(Eigen::Vector3f(was + float(w) * (to - was))));
    } else {
      pose.write(*node, rotation);
    }
  }

  if (result.reached)
    report(std::format("Reached ({} held).", goals.size()));
  else
    report(std::format("{:.1f} mm from the farthest target ({} held).",
                       result.positionError * 1000.0, goals.size()));
}

PhFullBodyIkComponent3d::PhFullBodyIkComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhFullBodyIkComponent3d::~PhFullBodyIkComponent3d() = default;

PhRef<PhNode3d>
PhFullBodyIkComponent3d::getEffectorTarget(PhFullBodyEffector effector) const {
  const auto e = static_cast<size_t>(effector);
  return e < kEffectors ? _impl->targets[e] : PhRef<PhNode3d>();
}

void PhFullBodyIkComponent3d::setEffectorTarget(PhFullBodyEffector effector,
                                                PhRef<PhNode3d> target) {
  const auto e = static_cast<size_t>(effector);
  if (e >= kEffectors)
    return;
  _impl->targets[e] = std::move(target);
  static constexpr std::array<const char *, kEffectors> kProperties = {
      "hipsTarget",      "headTarget",     "leftHandTarget",
      "rightHandTarget", "leftFootTarget", "rightFootTarget"};
  notifyPropertyChanged(kProperties[e]);
}

std::optional<PhKinematicTargetPlacement>
PhFullBodyIkComponent3d::effectorPlacement(PhFullBodyEffector effector) const {
  const auto e = static_cast<size_t>(effector);
  PhNode3d *root = getNode();
  if (e >= kEffectors || !root)
    return std::nullopt;
  const PhHumanoidFigure3d &figure = phHumanoidFigureOf(*root, _impl->map);
  PhNode3d *bone = figure.nodes[index(kEffectorBones[e])];
  if (!bone)
    return std::nullopt;
  return PhKinematicTargetPlacement{
      bone->getWorldMatrix(), root->getParent() ? root->getParent() : root,
      std::string(kEffectorNames[e]) + " Target"};
}

#define PH_EFFECTOR_ACCESSORS(Name, Effector)                                  \
  PhRef<PhNode3d> PhFullBodyIkComponent3d::get##Name##Target() const {         \
    return getEffectorTarget(PhFullBodyEffector::Effector);                    \
  }                                                                            \
  void PhFullBodyIkComponent3d::set##Name##Target(PhRef<PhNode3d> target) {    \
    setEffectorTarget(PhFullBodyEffector::Effector, std::move(target));        \
  }
PH_EFFECTOR_ACCESSORS(Hips, Hips)
PH_EFFECTOR_ACCESSORS(Head, Head)
PH_EFFECTOR_ACCESSORS(LeftHand, LeftHand)
PH_EFFECTOR_ACCESSORS(RightHand, RightHand)
PH_EFFECTOR_ACCESSORS(LeftFoot, LeftFoot)
PH_EFFECTOR_ACCESSORS(RightFoot, RightFoot)
#undef PH_EFFECTOR_ACCESSORS

double PhFullBodyIkComponent3d::getWeight() const { return _impl->weight; }
void PhFullBodyIkComponent3d::setWeight(double weight) {
  _impl->weight = std::clamp(weight, 0.0, 1.0);
  notifyPropertyChanged("weight");
}
bool PhFullBodyIkComponent3d::getMatchRotation() const {
  return _impl->matchRotation;
}
void PhFullBodyIkComponent3d::setMatchRotation(bool match) {
  _impl->matchRotation = match;
  notifyPropertyChanged("matchRotation");
}
bool PhFullBodyIkComponent3d::getPinFeet() const { return _impl->pinFeet; }
void PhFullBodyIkComponent3d::setPinFeet(bool pin) {
  _impl->pose.release(); // the feet it held may no longer be
  _impl->pinFeet = pin;
  notifyPropertyChanged("pinFeet");
}
bool PhFullBodyIkComponent3d::getMoveHips() const { return _impl->moveHips; }
void PhFullBodyIkComponent3d::setMoveHips(bool move) {
  _impl->moveHips = move;
  notifyPropertyChanged("moveHips");
}
const std::string &PhFullBodyIkComponent3d::getProvider() const {
  return _impl->provider;
}
void PhFullBodyIkComponent3d::setProvider(const std::string &name) {
  _impl->provider = name;
  notifyPropertyChanged("provider");
}

std::string PhFullBodyIkComponent3d::getStatus() const {
  std::lock_guard lock(_impl->statusMutex);
  return _impl->status;
}

void PhFullBodyIkComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  if (PhNode3d *root = getNode())
    _impl->solve(*root);
}

void PhFullBodyIkComponent3d::peelPose() { _impl->pose.peel(); }

void PhFullBodyIkComponent3d::onLoad() {
  PhComponent3d::onLoad();
  _impl->map.reset();
}

void PhFullBodyIkComponent3d::onUnload() {
  _impl->pose.release();
  PhComponent3d::onUnload();
}

void PhFullBodyIkComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->pose.release();
}

PH_REGISTRATION {
  PhEnum<PhFullBodyEffector>("FullBodyEffector")
      .module("Scene3d")
      .value("Hips", PhFullBodyEffector::Hips)
      .value("Head", PhFullBodyEffector::Head)
      .value("LeftHand", PhFullBodyEffector::LeftHand)
      .value("RightHand", PhFullBodyEffector::RightHand)
      .value("LeftFoot", PhFullBodyEffector::LeftFoot)
      .value("RightFoot", PhFullBodyEffector::RightFoot);

  PhType<PhFullBodyIkComponent3d>("FullBodyIkComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::ComponentCommands, "CreateFullBodyTargetsCommand")
      .property("hipsTarget", &PhFullBodyIkComponent3d::getHipsTarget,
                &PhFullBodyIkComponent3d::setHipsTarget)
      .meta(PhMeta::Description, "Where the hips go. Empty: they help.")
      .property("headTarget", &PhFullBodyIkComponent3d::getHeadTarget,
                &PhFullBodyIkComponent3d::setHeadTarget)
      .meta(PhMeta::Description, "Where the head goes.")
      .property("leftHandTarget", &PhFullBodyIkComponent3d::getLeftHandTarget,
                &PhFullBodyIkComponent3d::setLeftHandTarget)
      .meta(PhMeta::Description, "Where the left hand goes.")
      .property("rightHandTarget", &PhFullBodyIkComponent3d::getRightHandTarget,
                &PhFullBodyIkComponent3d::setRightHandTarget)
      .meta(PhMeta::Description, "Where the right hand goes.")
      .property("leftFootTarget", &PhFullBodyIkComponent3d::getLeftFootTarget,
                &PhFullBodyIkComponent3d::setLeftFootTarget)
      .meta(PhMeta::Description,
            "Where the left foot goes. Empty: where it stands, when pinned.")
      .property("rightFootTarget", &PhFullBodyIkComponent3d::getRightFootTarget,
                &PhFullBodyIkComponent3d::setRightFootTarget)
      .meta(PhMeta::Description,
            "Where the right foot goes. Empty: where it stands, when pinned.")
      .property("weight", &PhFullBodyIkComponent3d::getWeight,
                &PhFullBodyIkComponent3d::setWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Description,
            "How much of the solve shows over the pose under it.")
      .property("matchRotation", &PhFullBodyIkComponent3d::getMatchRotation,
                &PhFullBodyIkComponent3d::setMatchRotation)
      .meta(PhMeta::Description,
            "Turn each hand, foot, the head and the hips as its target is "
            "turned, as well as putting it there.")
      .property("pinFeet", &PhFullBodyIkComponent3d::getPinFeet,
                &PhFullBodyIkComponent3d::setPinFeet)
      .meta(PhMeta::Description,
            "Keep a foot with no target where the pose under it puts it, so "
            "the body reaches by bending rather than sliding.")
      .property("moveHips", &PhFullBodyIkComponent3d::getMoveHips,
                &PhFullBodyIkComponent3d::setMoveHips)
      .meta(PhMeta::Description,
            "Let the hips move, not only turn, to get the targets.")
      .property(
          "provider",
          [](const PhFullBodyIkComponent3d &c) { return c.getProvider(); },
          [](PhFullBodyIkComponent3d &c, const std::string &v) {
            c.setProvider(v);
          })
      .meta(PhMeta::Description,
            "The solver, by name (KinematicsServer.getProviderNames); empty is "
            "the engine's own.")
      .readonly_property("status", &PhFullBodyIkComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
