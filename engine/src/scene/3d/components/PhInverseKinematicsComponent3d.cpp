#include "scene/3d/components/PhInverseKinematicsComponent3d.hpp"

#include "PhEngine.hpp"
#include "device/actuator/PhActuator.hpp"
#include "kinematics/PhKinematicsServer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/physics/PhRobotComponent3d.hpp"

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <numbers>
#include <vector>

namespace {

constexpr double kDegree = std::numbers::pi / 180.0;

bool samePose(const PhKinematicPose &a, const PhKinematicPose &b) {
  return a.position.toEigen() == b.position.toEigen() &&
         a.rotation.toEigen().coeffs() == b.rotation.toEigen().coeffs();
}

} // namespace

struct PhInverseKinematicsComponent3d::Impl {
  PhRef<PhNode3d> tip;
  PhRef<PhNode3d> target;
  double rotationWeight = 0.0;
  double tolerance = 0.001;
  double angleTolerance = 1.0;
  std::string provider;
  bool driveDevice = false;
  int bones = 0;
  uint64_t settings = 0;

  // What the last solve was for, and its answer.
  PhKinematicModel model;
  std::unique_ptr<PhKinematicsSolver> solver;
  std::string solverProvider;
  PhKinematicPose goal;
  uint64_t settingsSeen = ~0ull;
  bool robotRan = false;
  std::vector<double> last;

  // The joint nodes this poses, put back to their zeros when it stops.
  std::vector<PhRef<PhNode3d>> posed;

  mutable std::mutex resultMutex;
  bool reached = false;
  std::map<std::string, double> coordinates;
  PhStatus status;

  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  // Back to their zeros, and saved as they stand again.
  void release() {
    for (auto &ref : posed)
      if (PhNode3d *node = ref.get())
        if (const PhTransformf *zero = node->savedPose()) {
          const PhTransformf rest = *zero;
          node->transform().setPosition(rest.position());
          node->transform().setRotation(rest.rotation());
          node->clearSavedPose();
        }
    posed.clear();
  }

  void pose(const PhKinematicTree3d &tree) {
    const std::vector<int> index = tree.model.coordinateIndices();
    std::vector<PhRef<PhNode3d>> now;
    for (size_t i = 0; i < tree.nodes.size(); ++i) {
      const PhKinematicJoint &joint = tree.model.joints[i];
      if (index[i] < 0 ||
          index[i] + joint.dof() > static_cast<int>(last.size()))
        continue;
      PhNode3d &node = *tree.nodes[i];
      if (!node.savedPose())
        node.setSavedPose(node.transform());
      const PhTransformf zero = *node.savedPose();
      phPoseJointNode(
          node, zero.position(), zero.rotation(), joint,
          std::span<const double>(last.data() + index[i],
                                  static_cast<size_t>(joint.dof())));
      now.emplace_back(&node);
    }
    // A joint that is no longer one of this robot's goes back to its zero.
    std::erase_if(posed, [&](const PhRef<PhNode3d> &ref) {
      return std::ranges::any_of(
          now, [&](const PhRef<PhNode3d> &n) { return n.get() == ref.get(); });
    });
    release();
    posed = std::move(now);
  }
};

PhInverseKinematicsComponent3d::PhInverseKinematicsComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhInverseKinematicsComponent3d::~PhInverseKinematicsComponent3d() = default;

PhRef<PhNode3d> PhInverseKinematicsComponent3d::getTip() const {
  return _impl->tip;
}
void PhInverseKinematicsComponent3d::setTip(PhRef<PhNode3d> tip) {
  _impl->tip = std::move(tip);
  ++_impl->settings;
  notifyPropertyChanged("tip");
}
PhRef<PhNode3d> PhInverseKinematicsComponent3d::getTarget() const {
  return _impl->target;
}
void PhInverseKinematicsComponent3d::setTarget(PhRef<PhNode3d> target) {
  _impl->target = std::move(target);
  ++_impl->settings;
  notifyPropertyChanged("target");
}

std::optional<PhKinematicTargetPlacement>
PhInverseKinematicsComponent3d::targetPlacement() const {
  PhNode3d *robot = getNode();
  if (!robot)
    return std::nullopt;
  PhNode3d *tip = _impl->tip.get();
  const PhNode3d &at = tip ? *tip : *robot;
  return PhKinematicTargetPlacement{
      at.getWorldMatrix(), robot->getParent() ? robot->getParent() : robot,
      at.getName() + " Target"};
}

double PhInverseKinematicsComponent3d::getRotationWeight() const {
  return _impl->rotationWeight;
}
void PhInverseKinematicsComponent3d::setRotationWeight(double weight) {
  _impl->rotationWeight = std::max(weight, 0.0);
  ++_impl->settings;
  notifyPropertyChanged("rotationWeight");
}
double PhInverseKinematicsComponent3d::getTolerance() const {
  return _impl->tolerance;
}
void PhInverseKinematicsComponent3d::setTolerance(double metres) {
  _impl->tolerance = std::max(metres, 1e-6);
  ++_impl->settings;
  notifyPropertyChanged("tolerance");
}
double PhInverseKinematicsComponent3d::getAngleTolerance() const {
  return _impl->angleTolerance;
}
void PhInverseKinematicsComponent3d::setAngleTolerance(double degrees) {
  _impl->angleTolerance = std::max(degrees, 1e-4);
  ++_impl->settings;
  notifyPropertyChanged("angleTolerance");
}
const std::string &PhInverseKinematicsComponent3d::getProvider() const {
  return _impl->provider;
}
void PhInverseKinematicsComponent3d::setProvider(const std::string &name) {
  _impl->provider = name;
  ++_impl->settings;
  notifyPropertyChanged("provider");
}
bool PhInverseKinematicsComponent3d::getDriveDevice() const {
  return _impl->driveDevice;
}
void PhInverseKinematicsComponent3d::setDriveDevice(bool drive) {
  _impl->driveDevice = drive;
  ++_impl->settings;
  notifyPropertyChanged("driveDevice");
}

int PhInverseKinematicsComponent3d::getBones() const { return _impl->bones; }
void PhInverseKinematicsComponent3d::setBones(int bones) {
  _impl->bones = std::max(bones, 0);
  ++_impl->settings;
  notifyPropertyChanged("bones");
}

bool PhInverseKinematicsComponent3d::isReached() const {
  std::lock_guard lock(_impl->resultMutex);
  return _impl->reached;
}
std::map<std::string, double>
PhInverseKinematicsComponent3d::getCoordinates() const {
  std::lock_guard lock(_impl->resultMutex);
  return _impl->coordinates;
}
PhDiagnostic PhInverseKinematicsComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhInverseKinematicsComponent3d::onUpdateContent() {
  PhComponent3d::onUpdateContent();
  Impl &impl = *_impl;
  PhNode3d *root = getNode();
  PhNode3d *tip = impl.tip.get();
  PhNode3d *target = impl.target.get();
  if (!root)
    return;

  // While the robot runs, the joints are its: it set their zeros, and it puts
  // them back. Forget them without touching them.
  auto *robot = root->getComponent<PhRobotComponent3d>();
  const bool robotRuns = robot && robot->isEnabled() && robot->isStarted();
  if (robotRuns)
    impl.posed.clear();

  if (!tip || !target) {
    impl.release();
    impl.report(
        PhDiagnostic::info("Choose the tip, and the target it is to reach."));
    return;
  }
  // A skeleton's bones turn freely: the `bones` nodes above the tip, below
  // this one.
  std::vector<const PhNode3d *> bones;
  for (const PhNode3d *at = tip->getParent();
       at && at != root && static_cast<int>(bones.size()) < impl.bones;
       at = at->getParent())
    bones.push_back(at);
  const PhKinematicTree3d tree =
      phKinematicTreeOf(*root, target, [&](const PhNode3d &node) {
        return std::ranges::find(bones, &node) != bones.end();
      });
  const int tipLink = tree.model.findLink(tip->getId());
  if (tipLink < 0) {
    impl.release();
    impl.report(PhDiagnostic::error("The tip must be a node under this one."));
    return;
  }

  bool changed =
      impl.settingsSeen != impl.settings || robotRuns != impl.robotRan;
  if (!impl.solver || !(tree.model == impl.model) ||
      impl.solverProvider != impl.provider) {
    auto *server = PhEngine::getInstance().findSubsystem<PhKinematicsServer>();
    impl.solver =
        server ? server->createSolver(tree.model, impl.provider)
               : phCreateDlsKinematicsProvider()->createSolver(tree.model);
    impl.solverProvider = impl.provider;
    const auto count = static_cast<size_t>(tree.model.coordinateCount());
    if (impl.last.size() != count)
      impl.last.assign(count, 0.0);
    impl.model = tree.model;
    changed = true;
  }
  if (!impl.solver) {
    impl.release();
    impl.report(PhDiagnostic::error("No kinematics provider \"" +
                                    impl.provider +
                                    "\" that can solve this robot."));
    return;
  }

  const PhKinematicPose goal = phPoseInFrameOf(*root, *target);
  changed = changed || !samePose(goal, impl.goal);
  if (changed) {
    impl.goal = goal;
    impl.settingsSeen = impl.settings;
    impl.robotRan = robotRuns;

    PhIkRequest request;
    request.seed = impl.last;
    const std::vector<int> index = tree.model.coordinateIndices();
    if (robotRuns)
      // From where the robot is: the nearest answer to it.
      for (size_t i = 0; i < tree.nodes.size(); ++i)
        if (const int dof = tree.model.joints[i].dof(); index[i] >= 0) {
          const PhTransformf &zero = phZeroTransformOf(*tree.nodes[i]);
          const auto at = request.seed.begin() + index[i];
          const std::vector<double> near(at, at + dof);
          phMeasureJointNode(*tree.nodes[i], zero.position(), zero.rotation(),
                             tree.model.joints[i], near,
                             std::span<double>(&*at, static_cast<size_t>(dof)));
        }
    PhIkTarget wanted;
    wanted.link = tipLink;
    wanted.position = goal.position;
    wanted.rotation = goal.rotation;
    wanted.rotationWeight = impl.rotationWeight;
    request.targets.push_back(wanted);
    request.positionTolerance = impl.tolerance;
    request.rotationTolerance = impl.angleTolerance * kDegree;
    const PhIkResult result = impl.solver->solve(request);
    impl.last = result.coordinates;

    std::map<std::string, double> named;
    // A device's joints, by name; a bone's turn is not one coordinate.
    for (size_t i = 0; i < tree.model.joints.size(); ++i)
      if (index[i] >= 0 && tree.model.joints[i].dof() == 1)
        named[tree.model.joints[i].name] = impl.last[index[i]];
    char text[96];
    if (result.reached)
      std::snprintf(text, sizeof text, "Reached.");
    else
      std::snprintf(text, sizeof text,
                    "Cannot reach the target: %.1f mm and %.1f degrees off.",
                    result.positionError * 1000.0,
                    result.rotationError / kDegree);
    {
      std::lock_guard lock(impl.resultMutex);
      impl.reached = result.reached;
      impl.coordinates = named;
      impl.status.report(result.reached ? PhDiagnostic::ok(text)
                                        : PhDiagnostic::warning(text));
    }

    if (robotRuns && impl.driveDevice)
      if (PhSensorSourceResource *device = robot->getDevice().get())
        for (const auto &[name, value] : named)
          if (const auto actuator = device->findActuator(name))
            actuator->command(static_cast<float>(value));
  }

  // Every step, not only when solved: something else may have put the joints
  // back (the end of a run restores the scene).
  if (!robotRuns)
    impl.pose(tree);
}

void PhInverseKinematicsComponent3d::onUnload() {
  _impl->release();
  PhComponent3d::onUnload();
}

void PhInverseKinematicsComponent3d::onEnabledChanged(bool enabled) {
  if (!enabled)
    _impl->release();
  else
    ++_impl->settings; // pose again at once
}

PH_REGISTRATION {
  PhType<PhInverseKinematicsComponent3d>("InverseKinematicsComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::ComponentCommands, "CreateIkTargetCommand")
      .property("tip", &PhInverseKinematicsComponent3d::getTip,
                &PhInverseKinematicsComponent3d::setTip)
      .meta(PhMeta::Description,
            "The node under this one that is put on the target: the gripper, "
            "or a child marking the tool's tip.")
      .property("target", &PhInverseKinematicsComponent3d::getTarget,
                &PhInverseKinematicsComponent3d::setTarget)
      .meta(PhMeta::Description,
            "The node the tip is to reach. Move it with the gizmo and the arm "
            "follows. Best outside the robot, so it does not move with it.")
      .property("rotationWeight",
                &PhInverseKinematicsComponent3d::getRotationWeight,
                &PhInverseKinematicsComponent3d::setRotationWeight)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "How much the tip's rotation matters: 0 only where it is, 1 a "
            "radian off as much as the robot's reach off. An arm of fewer than "
            "six joints cannot match every rotation.")
      .property("tolerance", &PhInverseKinematicsComponent3d::getTolerance,
                &PhInverseKinematicsComponent3d::setTolerance)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "Close enough, in metres.")
      .property("angleTolerance",
                &PhInverseKinematicsComponent3d::getAngleTolerance,
                &PhInverseKinematicsComponent3d::setAngleTolerance)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description,
            "Close enough for the rotation, in degrees, when it is asked for.")
      .property(
          "provider",
          [](const PhInverseKinematicsComponent3d &c) {
            return c.getProvider();
          },
          [](PhInverseKinematicsComponent3d &c, const std::string &v) {
            c.setProvider(v);
          })
      .meta(PhMeta::ProviderKind, "kinematics")
      .meta(PhMeta::Description,
            "The solver, by name (KinematicsServer.getProviderNames); empty is "
            "the engine's own.")
      .property("bones", &PhInverseKinematicsComponent3d::getBones,
                &PhInverseKinematicsComponent3d::setBones)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How many nodes above the tip turn freely, as a skeleton's bones "
            "do (2 for an arm from the hand: forearm and upper arm). 0 for a "
            "robot, whose joints say how they move.")
      .property("driveDevice", &PhInverseKinematicsComponent3d::getDriveDevice,
                &PhInverseKinematicsComponent3d::setDriveDevice)
      .meta(PhMeta::Description,
            "While this node's robot runs, send the answer to its device's "
            "actuators: the simulation, or the real robot. Off, the robot is "
            "only solved for.")
      .readonly_property("reached", &PhInverseKinematicsComponent3d::isReached)
      .meta(PhMeta::Transient, true)
      .readonly_property("coordinates",
                         &PhInverseKinematicsComponent3d::getCoordinates)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Each joint's coordinate in the last answer, by name: radians or "
            "metres from where the joint is saved.")
      .readonly_property("status", &PhInverseKinematicsComponent3d::getStatus)
      .meta(PhMeta::Transient, true);
}
