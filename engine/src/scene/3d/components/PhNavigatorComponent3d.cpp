#include "scene/3d/components/PhNavigatorComponent3d.hpp"

#include "cv/PhOccupancyGrid.hpp"
#include "cv/PhPathPlanning.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhClearanceComponent3d.hpp"

#include <algorithm>
#include <format>

namespace {
// Off the path by more than this, it plans again at once.
constexpr float kOffPath = 0.4f;

const char *pathResultText(PhPathResult result) {
  switch (result) {
  case PhPathResult::GoalBlocked:
    return "The goal is in the way, with no free floor near it.";
  case PhPathResult::NoPath:
    return "No way to the goal.";
  case PhPathResult::Found:
    break;
  }
  return "";
}
} // namespace

struct PhNavigatorComponent3d::Impl {
  bool active = false;
  PhVector3f goal = PhVector3f::Zero();
  PhPathOptions path;
  PhFollowOptions follow;
  PhVector3f faceAt = PhVector3f::Zero();
  float replanPeriod = 0.5f;

  bool goalChanged = true;
  double sincePlan = 0.0;
  PhPath planned;
  float floorY = 0.0f;
  int plans = 0;
  PhWalkCommand command;
  PhNavigationState state = PhNavigationState::Idle;
  PhStatus status;

  void halt(PhNavigationState now, PhDiagnostic why) {
    command = PhWalkCommand{};
    state = now;
    status.report(std::move(why));
  }
};

PhNavigatorComponent3d::PhNavigatorComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhNavigatorComponent3d::~PhNavigatorComponent3d() = default;

bool PhNavigatorComponent3d::isActive() const { return _impl->active; }

void PhNavigatorComponent3d::setActive(bool active) {
  if (_impl->active == active)
    return;
  _impl->active = active;
  _impl->goalChanged = true;
  if (active)
    _impl->plans = 0;
  notifyPropertyChanged("active");
}

PhVector3f PhNavigatorComponent3d::getGoal() const { return _impl->goal; }

void PhNavigatorComponent3d::setGoal(const PhVector3f &goal) {
  if (_impl->goal == goal)
    return;
  _impl->goal = goal;
  _impl->goalChanged = true;
  notifyPropertyChanged("goal");
}

void PhNavigatorComponent3d::navigateTo(const PhVector3f &goal) {
  setGoal(goal);
  setActive(true);
}

void PhNavigatorComponent3d::stop() { setActive(false); }

#define PH_NAVIGATOR_VALUE(Type, Get, Set, field, name, clamp)                 \
  Type PhNavigatorComponent3d::Get() const { return _impl->field; }            \
  void PhNavigatorComponent3d::Set(Type value) {                               \
    value = clamp;                                                             \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    notifyPropertyChanged(name);                                               \
  }

PH_NAVIGATOR_VALUE(float, getRadius, setRadius, path.radius, "radius",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getComfort, setComfort, path.comfort, "comfort",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getNearCost, setNearCost, path.nearCost, "nearCost",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(bool, getUnknownBlocks, setUnknownBlocks, path.unknownBlocks,
                   "unknownBlocks", value)
PH_NAVIGATOR_VALUE(float, getUnknownCost, setUnknownCost, path.unknownCost,
                   "unknownCost", std::max(1.0f, value))
PH_NAVIGATOR_VALUE(float, getGoalReach, setGoalReach, path.goalReach,
                   "goalReach", std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getReplanPeriod, setReplanPeriod, replanPeriod,
                   "replanPeriod", std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getSpeed, setSpeed, follow.speed, "speed",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getYawRate, setYawRate, follow.yawRate, "yawRate",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getLookahead, setLookahead, follow.lookahead,
                   "lookahead", std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getYawGain, setYawGain, follow.yawGain, "yawGain",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getTurnInPlace, setTurnInPlace, follow.turnInPlace,
                   "turnInPlace", std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getArrive, setArrive, follow.arrive, "arrive",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getSlowDown, setSlowDown, follow.slowDown, "slowDown",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getMinSpeed, setMinSpeed, follow.minSpeed, "minSpeed",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getSideGain, setSideGain, follow.sideGain, "sideGain",
                   std::max(0.0f, value))
PH_NAVIGATOR_VALUE(float, getKeepPath, setKeepPath, path.keepPath, "keepPath",
                   std::clamp(value, 0.0f, 0.9f))
PH_NAVIGATOR_VALUE(float, getStopShort, setStopShort, follow.stopShort,
                   "stopShort", std::max(0.0f, value))
PH_NAVIGATOR_VALUE(bool, isFace, setFace, follow.face, "face", value)
PH_NAVIGATOR_VALUE(float, getFaceOffset, setFaceOffset, follow.faceOffset,
                   "faceOffset", std::clamp(value, 0.0f, 3.1416f))
PH_NAVIGATOR_VALUE(float, getSideSpeed, setSideSpeed, follow.sideSpeed,
                   "sideSpeed", std::max(0.0f, value))

#undef PH_NAVIGATOR_VALUE

PhVector3f PhNavigatorComponent3d::getFaceAt() const { return _impl->faceAt; }

void PhNavigatorComponent3d::setFaceAt(const PhVector3f &point) {
  if (_impl->faceAt == point)
    return;
  _impl->faceAt = point;
  _impl->follow.faceAt = PhVector2f(point.x(), point.z());
  notifyPropertyChanged("faceAt");
}

float PhNavigatorComponent3d::getCommandX() const {
  return _impl->command.forward;
}
float PhNavigatorComponent3d::getCommandY() const {
  return _impl->command.left;
}
float PhNavigatorComponent3d::getCommandYaw() const {
  return _impl->command.yaw;
}
PhNavigationState PhNavigatorComponent3d::getState() const {
  return _impl->state;
}
float PhNavigatorComponent3d::getRemaining() const {
  return _impl->command.remaining;
}
float PhNavigatorComponent3d::getPathLength() const {
  return _impl->planned.length;
}

std::vector<PhVector3f> PhNavigatorComponent3d::getPath() const {
  std::vector<PhVector3f> out;
  out.reserve(_impl->planned.points.size());
  for (const PhVector2f &p : _impl->planned.points)
    out.emplace_back(p.x(), _impl->floorY, p.y());
  return out;
}

int PhNavigatorComponent3d::getPlans() const { return _impl->plans; }

PhDiagnostic PhNavigatorComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhNavigatorComponent3d::onStart() {
  _impl->planned = PhPath{};
  _impl->goalChanged = true;
  _impl->halt(PhNavigationState::Idle, PhDiagnostic::info("Not going."));
}

void PhNavigatorComponent3d::onUpdate(double deltaTime) {
  Impl &impl = *_impl;
  impl.sincePlan += deltaTime;
  if (!impl.active) {
    impl.planned = PhPath{};
    return impl.halt(PhNavigationState::Idle, PhDiagnostic::info("Not going."));
  }
  PhNode3d *node = getNode();
  auto *clearance =
      node ? node->getComponent<PhClearanceComponent3d>() : nullptr;
  if (!clearance)
    return impl.halt(
        PhNavigationState::Waiting,
        PhDiagnostic::warning("Needs a Clearance component on the same node: "
                              "the map and where the robot is on it."));
  const auto grid = clearance->getGrid();
  if (!clearance->isValid() || !grid)
    return impl.halt(PhNavigationState::Waiting,
                     PhDiagnostic::info("Waiting for the map and the pose."));
  const PhVector2f at = clearance->getBasePosition();
  const PhVector2f heading = clearance->getBaseHeading();
  const PhVector2f goal(impl.goal.x(), impl.goal.z());

  const bool off =
      !impl.planned.points.empty() && impl.command.offPath > kOffPath;
  if (impl.goalChanged || off || impl.sincePlan >= impl.replanPeriod) {
    impl.goalChanged = false;
    impl.sincePlan = 0.0;
    const std::vector<PhVector2f> previous = std::move(impl.planned.points);
    impl.planned = phPlanPath(*grid, at, goal, impl.path, previous);
    impl.floorY = grid->floorY;
    ++impl.plans;
  }
  if (impl.planned.result != PhPathResult::Found) {
    const PhPathResult result = impl.planned.result;
    impl.planned.points.clear();
    impl.planned.result = result;
    return impl.halt(PhNavigationState::NoPath,
                     PhDiagnostic::warning(pathResultText(result)));
  }

  impl.command = phFollowPath(impl.planned.points, at, heading, impl.follow);
  if (impl.command.arrived) {
    impl.state = PhNavigationState::Arrived;
    impl.status.report(PhDiagnostic::ok(
        std::format("There, {:.2f} m from the goal.", impl.command.remaining)));
    return;
  }
  impl.state = PhNavigationState::Going;
  const bool moved = (impl.planned.goal - goal).length() > 1e-3f;
  impl.status.report(PhDiagnostic::ok(std::format(
      "Going: {:.2f} m left, {} corners{}; forward {:.2f} m/s, left {:.2f} "
      "m/s, turning {:.2f} rad/s.",
      impl.command.remaining, impl.planned.points.size(),
      moved ? ", the goal moved out of the way" : "", impl.command.forward,
      impl.command.left, impl.command.yaw)));
}

PH_REGISTRATION {
  PhEnum<PhNavigationState>("NavigationState")
      .module("Scene3d")
      .value("Idle", PhNavigationState::Idle)
      .value("Waiting", PhNavigationState::Waiting)
      .value("Going", PhNavigationState::Going)
      .value("Arrived", PhNavigationState::Arrived)
      .value("NoPath", PhNavigationState::NoPath);

  PhType<PhNavigatorComponent3d>("NavigatorComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Sensor")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Walks a robot to a goal on the floor, round what is in the "
                 "way: a path on the occupancy grid of the Clearance "
                 "component beside it, and the walking commands that follow "
                 "it.")
      .method("navigateTo", &PhNavigatorComponent3d::navigateTo)
      .method("stop", &PhNavigatorComponent3d::stop)
      .property("active", &PhNavigatorComponent3d::isActive,
                &PhNavigatorComponent3d::setActive)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Going to the goal; off, it commands nothing.")
      .property("goal", &PhNavigatorComponent3d::getGoal,
                &PhNavigatorComponent3d::setGoal)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Where to go, in the map's frame: x and z on the floor (y is not "
            "used).")
      .property("radius", &PhNavigatorComponent3d::getRadius,
                &PhNavigatorComponent3d::setRadius)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "The path keeps the base at least this far from anything in the "
            "way: the robot's footprint's corners' circle, for turning on the "
            "spot.")
      .property("comfort", &PhNavigatorComponent3d::getComfort,
                &PhNavigatorComponent3d::setComfort)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Nearer than this to anything costs more: the path keeps to the "
            "middle of a gap.")
      .property("nearCost", &PhNavigatorComponent3d::getNearCost,
                &PhNavigatorComponent3d::setNearCost)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "How much more: at Radius a metre costs 1 + this many.")
      .property("unknownBlocks", &PhNavigatorComponent3d::getUnknownBlocks,
                &PhNavigatorComponent3d::setUnknownBlocks)
      .meta(PhMeta::Description,
            "Floor the map has not seen is in the way; off, it costs more.")
      .property("unknownCost", &PhNavigatorComponent3d::getUnknownCost,
                &PhNavigatorComponent3d::setUnknownCost)
      .meta(PhMeta::Min, 1.0f)
      .meta(PhMeta::Description,
            "A metre of unseen floor costs this many of seen free floor.")
      .property("goalReach", &PhNavigatorComponent3d::getGoalReach,
                &PhNavigatorComponent3d::setGoalReach)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "A goal in the way (a person stands on their own floor) moves to "
            "the nearest free floor as far as this.")
      .property("replanPeriod", &PhNavigatorComponent3d::getReplanPeriod,
                &PhNavigatorComponent3d::setReplanPeriod)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Plans again this often: the map and what the depth sees change.")
      .property("speed", &PhNavigatorComponent3d::getSpeed,
                &PhNavigatorComponent3d::setSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "Walks forward at most this fast.")
      .property("yawRate", &PhNavigatorComponent3d::getYawRate,
                &PhNavigatorComponent3d::setYawRate)
      .meta(PhMeta::Unit, "rad/s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "Turns at most this fast.")
      .property("lookahead", &PhNavigatorComponent3d::getLookahead,
                &PhNavigatorComponent3d::setLookahead)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Aims this far along the path from where it is on it.")
      .property("yawGain", &PhNavigatorComponent3d::getYawGain,
                &PhNavigatorComponent3d::setYawGain)
      .meta(PhMeta::Unit, "1/s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Turns this many rad/s for each radian it aims off.")
      .property("turnInPlace", &PhNavigatorComponent3d::getTurnInPlace,
                &PhNavigatorComponent3d::setTurnInPlace)
      .meta(PhMeta::Unit, "rad")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Aiming further off than this, it turns on the spot.")
      .property("arrive", &PhNavigatorComponent3d::getArrive,
                &PhNavigatorComponent3d::setArrive)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "Within this of the goal it is there.")
      .property("slowDown", &PhNavigatorComponent3d::getSlowDown,
                &PhNavigatorComponent3d::setSlowDown)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Within this of the goal it slows with the distance left.")
      .property("minSpeed", &PhNavigatorComponent3d::getMinSpeed,
                &PhNavigatorComponent3d::setMinSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Walking, never slower than this: below it a gait shuffles.")
      .property("sideGain", &PhNavigatorComponent3d::getSideGain,
                &PhNavigatorComponent3d::setSideGain)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Steps sideways towards the path, m/s for each metre off it; 0 "
            "never.")
      .property("keepPath", &PhNavigatorComponent3d::getKeepPath,
                &PhNavigatorComponent3d::setKeepPath)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 0.9f)
      .meta(PhMeta::Description,
            "Planned again, a metre along the old path costs this share less: "
            "between two ways round something about as long, it keeps to one.")
      .property("stopShort", &PhNavigatorComponent3d::getStopShort,
                &PhNavigatorComponent3d::setStopShort)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Stops this far short of the goal, along the path: following "
            "someone, behind them.")
      .property("face", &PhNavigatorComponent3d::isFace,
                &PhNavigatorComponent3d::setFace)
      .meta(PhMeta::Description,
            "Faces Face At as it walks, stepping sideways along the path: "
            "someone it follows stays in the camera's view.")
      .property("faceAt", &PhNavigatorComponent3d::getFaceAt,
                &PhNavigatorComponent3d::setFaceAt)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The point to face, on the map's floor.")
      .property("faceOffset", &PhNavigatorComponent3d::getFaceOffset,
                &PhNavigatorComponent3d::setFaceOffset)
      .meta(PhMeta::Unit, "rad")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 3.1416f)
      .meta(PhMeta::Description,
            "Facing it, no further than this off the way it walks.")
      .property("sideSpeed", &PhNavigatorComponent3d::getSideSpeed,
                &PhNavigatorComponent3d::setSideSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "Facing it, sideways no faster than this: a gait's sideways "
            "speed.")
      .readonly_property("commandX", &PhNavigatorComponent3d::getCommandX)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description, "How fast to walk forward now.")
      .readonly_property("commandY", &PhNavigatorComponent3d::getCommandY)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description, "How fast to walk to the left now.")
      .readonly_property("commandYaw", &PhNavigatorComponent3d::getCommandYaw)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "rad/s")
      .meta(PhMeta::Description, "How fast to turn to the left now.")
      .readonly_property("state", &PhNavigatorComponent3d::getState)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Idle, waiting for the map, going, arrived, or no path.")
      .readonly_property("remaining", &PhNavigatorComponent3d::getRemaining)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Along the path, from the robot to its end.")
      .readonly_property("pathLength", &PhNavigatorComponent3d::getPathLength)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "The whole path, as last planned.")
      .readonly_property("path", &PhNavigatorComponent3d::getPath)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The path's corners on the map's floor, from the robot to the "
            "goal.")
      .readonly_property("plans", &PhNavigatorComponent3d::getPlans)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Times it planned since told to go.")
      .readonly_property("status", &PhNavigatorComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Where it is going, or why not.");
}
