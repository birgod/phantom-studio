#include "scene/3d/components/PhFullBodyIkComponent3d.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/PhFullBodySolve3d.hpp"
#include "scene/3d/PhHumanoid3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPoseOverride3d.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <mutex>

namespace {

using Bone = PhHumanoidBone;

constexpr size_t kEffectors = static_cast<size_t>(PhFullBodyEffector::Count);
constexpr std::array<Bone, kEffectors> kEffectorBones = {
    Bone::Hips,      Bone::Head,     Bone::LeftHand,
    Bone::RightHand, Bone::LeftFoot, Bone::RightFoot};
constexpr std::array<const char *, kEffectors> kEffectorNames = {
    "Hips", "Head", "Left Hand", "Right Hand", "Left Foot", "Right Foot"};

size_t index(Bone b) { return static_cast<size_t>(b); }

} // namespace

struct PhFullBodyIkComponent3d::Impl {
  std::array<PhRef<PhNode3d>, kEffectors> targets;
  double weight = 1.0;
  bool matchRotation = false;
  bool pinFeet = true;
  bool moveHips = true;
  double maxStretch = 1.0;
  std::string provider;

  PhHumanoidMap3d map;
  PhPoseOverride3d pose;
  PhStatus status;
  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
  void stop(PhDiagnostic why) {
    pose.release();
    report(std::move(why));
  }

  void solve(PhNode3d &root);
};

void PhFullBodyIkComponent3d::Impl::solve(PhNode3d &root) {
  const PhHumanoidFigure3d &figure = phHumanoidFigureOf(root, map);
  const PhHumanoidNodes3d &nodes = figure.nodes;
  if (!nodes[index(Bone::Hips)])
    return stop(PhDiagnostic::error(
        "No hips found under this node: name them in a Humanoid "
        "component."));

  // What is held: every effector with a target, and the feet with none when
  // they are pinned (where the pose under puts them, read below).
  std::vector<PhFullBodyGoal> goals;
  std::vector<PhNode3d *> targetOf;
  for (size_t e = 0; e < kEffectors; ++e) {
    const Bone bone = kEffectorBones[e];
    if (!nodes[index(bone)])
      continue;
    PhNode3d *target = targets[e].get();
    if (target ||
        (pinFeet && (bone == Bone::LeftFoot || bone == Bone::RightFoot))) {
      goals.push_back({bone});
      targetOf.push_back(target);
    }
  }
  if (std::find_if(targetOf.begin(), targetOf.end(),
                   [](PhNode3d *t) { return t != nullptr; }) == targetOf.end())
    return stop(PhDiagnostic::info(
        "Choose a target for a hand, a foot, the head or the hips."));

  const auto inPlay = phFullBodyBonesInPlay(figure, goals);
  for (size_t b = 0; b < kPhHumanoidBoneCount; ++b)
    if (inPlay[b])
      pose.under(*nodes[b]);
  if (weight <= 0.0)
    return report(PhDiagnostic::info("Weight 0: the pose under it."));
  for (size_t g = 0; g < goals.size(); ++g) {
    PhFullBodyGoal &goal = goals[g];
    goal.where = phFrameInRoot(
        targetOf[g] ? *targetOf[g] : *nodes[index(goal.bone)], root);
    goal.rotationWeight = !targetOf[g] || matchRotation ? 1.0 : 0.0;
  }

  PhFullBodySolveOptions options;
  options.moveHips = moveHips;
  options.maxStretch = maxStretch;
  options.weight = weight;
  options.provider = provider;
  const PhFullBodySolveResult result =
      phSolveFullBody3d(root, figure, goals, options,
                        [&](PhNode3d &node, const PhQuaternionf &rotation,
                            const PhVector3f *position) {
                          if (position)
                            pose.write(node, rotation, *position);
                          else
                            pose.write(node, rotation);
                        });
  if (!result.problem.empty())
    return stop(PhDiagnostic::error(result.problem));
  if (result.reached)
    report(PhDiagnostic::ok(std::format("Reached ({} held).", goals.size())));
  else
    report(PhDiagnostic::warning(
        std::format("{:.1f} mm from the farthest target ({} held).",
                    result.positionError * 1000.0, goals.size())));
}

PhFullBodyIkComponent3d::PhFullBodyIkComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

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
double PhFullBodyIkComponent3d::getMaxStretch() const {
  return _impl->maxStretch;
}
void PhFullBodyIkComponent3d::setMaxStretch(double factor) {
  _impl->maxStretch = std::clamp(factor, 1.0, 3.0);
  notifyPropertyChanged("maxStretch");
}
const std::string &PhFullBodyIkComponent3d::getProvider() const {
  return _impl->provider;
}
void PhFullBodyIkComponent3d::setProvider(const std::string &name) {
  _impl->provider = name;
  notifyPropertyChanged("provider");
}

PhDiagnostic PhFullBodyIkComponent3d::getStatus() const {
  return _impl->status.get();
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
      .property("maxStretch", &PhFullBodyIkComponent3d::getMaxStretch,
                &PhFullBodyIkComponent3d::setMaxStretch)
      .meta(PhMeta::Min, 1.0)
      .meta(PhMeta::Max, 2.0)
      .meta(PhMeta::Description,
            "How much longer -- or shorter, to its inverse -- a bone may grow "
            "to get a target turning cannot. Dearer than any turn. 1: never.")
      .property(
          "provider",
          [](const PhFullBodyIkComponent3d &c) { return c.getProvider(); },
          [](PhFullBodyIkComponent3d &c, const std::string &v) {
            c.setProvider(v);
          })
      .meta(PhMeta::ProviderKind, "kinematics")
      .meta(PhMeta::Description,
            "The solver, by name (ProviderServer.getNames(\"kinematics\")); "
            "empty is "
            "the engine's own.")
      .readonly_property("status", &PhFullBodyIkComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
