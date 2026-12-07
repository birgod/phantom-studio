#include "scene/3d/components/PhClearanceComponent3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "cv/PhOccupancyGrid.hpp"
#include "device/sensor/PhSensors.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

struct PhClearanceComponent3d::Impl {
  PhRef<PhSensorSourceResource> source;
  std::string gridSensor, poseSensor;
  PhVector3f poseOnRobot = PhVector3f::Zero();
  PhVector3f poseOnRobotRotation = PhVector3f::Zero();
  float length = 0.3f;
  float width = 0.25f;
  float range = 2.0f;
  bool unknownBlocks = false;
  float poseTimeout = 0.5f;

  PhClearance room;
  bool valid = false;
  PhStatus status;

  void lost(PhDiagnostic why) {
    valid = false;
    room = PhClearance{};
    status.report(std::move(why));
  }
};

PhClearanceComponent3d::PhClearanceComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhClearanceComponent3d::~PhClearanceComponent3d() = default;

PhRef<PhSensorSourceResource> PhClearanceComponent3d::getSource() const {
  return _impl->source.shared();
}

void PhClearanceComponent3d::setSource(PhRef<PhSensorSourceResource> source) {
  if (_impl->source.shared() == source.shared())
    return;
  _impl->source = source.shared();
  notifyPropertyChanged("source");
}

#define PH_CLEARANCE_TEXT(Get, Set, field, name)                               \
  const std::string &PhClearanceComponent3d::Get() const {                     \
    return _impl->field;                                                       \
  }                                                                            \
  void PhClearanceComponent3d::Set(const std::string &value) {                 \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    notifyPropertyChanged(name);                                               \
  }

PH_CLEARANCE_TEXT(getGridSensor, setGridSensor, gridSensor, "gridSensor")
PH_CLEARANCE_TEXT(getPoseSensor, setPoseSensor, poseSensor, "poseSensor")

#undef PH_CLEARANCE_TEXT

std::string PhClearanceComponent3d::getGridSensorListStr() const {
  auto *source = _impl->source.get();
  return source ? source->getSensorListStr(PhOccupancyGridFrame::kKind)
                : std::string();
}

std::string PhClearanceComponent3d::getPoseSensorListStr() const {
  auto *source = _impl->source.get();
  return source ? source->getSensorListStr(PhPoseFrame::kKind) : std::string();
}

#define PH_CLEARANCE_VALUE(Type, Get, Set, field, name, clamp)                 \
  Type PhClearanceComponent3d::Get() const { return _impl->field; }            \
  void PhClearanceComponent3d::Set(Type value) {                               \
    value = clamp;                                                             \
    if (_impl->field == value)                                                 \
      return;                                                                  \
    _impl->field = value;                                                      \
    notifyPropertyChanged(name);                                               \
  }

PH_CLEARANCE_VALUE(float, getLength, setLength, length, "length",
                   std::max(0.0f, value))
PH_CLEARANCE_VALUE(float, getWidth, setWidth, width, "width",
                   std::max(0.0f, value))
PH_CLEARANCE_VALUE(float, getRange, setRange, range, "range",
                   std::max(0.0f, value))
PH_CLEARANCE_VALUE(bool, getUnknownBlocks, setUnknownBlocks, unknownBlocks,
                   "unknownBlocks", value)
PH_CLEARANCE_VALUE(float, getPoseTimeout, setPoseTimeout, poseTimeout,
                   "poseTimeout", std::max(0.0f, value))

#undef PH_CLEARANCE_VALUE

PhVector3f PhClearanceComponent3d::getPoseOnRobot() const {
  return _impl->poseOnRobot;
}

void PhClearanceComponent3d::setPoseOnRobot(const PhVector3f &position) {
  if (_impl->poseOnRobot == position)
    return;
  _impl->poseOnRobot = position;
  notifyPropertyChanged("poseOnRobot");
}

PhVector3f PhClearanceComponent3d::getPoseOnRobotRotation() const {
  return _impl->poseOnRobotRotation;
}

void PhClearanceComponent3d::setPoseOnRobotRotation(const PhVector3f &degrees) {
  if (_impl->poseOnRobotRotation == degrees)
    return;
  _impl->poseOnRobotRotation = degrees;
  notifyPropertyChanged("poseOnRobotRotation");
}

float PhClearanceComponent3d::getAhead() const { return _impl->room.ahead; }
float PhClearanceComponent3d::getBehind() const { return _impl->room.behind; }
float PhClearanceComponent3d::getLeft() const { return _impl->room.left; }
float PhClearanceComponent3d::getRight() const { return _impl->room.right; }
float PhClearanceComponent3d::getNearest() const { return _impl->room.nearest; }
int PhClearanceComponent3d::getInside() const { return _impl->room.inside; }
bool PhClearanceComponent3d::isValid() const { return _impl->valid; }

PhDiagnostic PhClearanceComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhClearanceComponent3d::onStart() {
  _impl->lost(PhDiagnostic::info("Waiting for the map."));
}

void PhClearanceComponent3d::onUpdate(double) {
  Impl &impl = *_impl;
  auto *source = impl.source.get();
  if (!source)
    return impl.lost(PhDiagnostic::info(
        "Choose the source: a SLAM asset, its occupancy grid and pose."));
  const auto gridSensor = source->find<PhOccupancyGridSensor>(impl.gridSensor);
  const auto poseSensor = source->find<PhPoseSensor>(impl.poseSensor);
  if (!gridSensor || !poseSensor)
    return impl.lost(PhDiagnostic::warning(
        "The source has no occupancy grid or no pose sensor."));
  const auto grid = gridSensor->latest();
  if (!grid || grid->cells.empty())
    return impl.lost(PhDiagnostic::info("Waiting for the map."));
  const auto pose = poseSensor->latest();
  if (!pose)
    return impl.lost(PhDiagnostic::info("Waiting for the pose."));
  const float age = (PhFrameStamp::now() - pose->stamp.hostTimeNs) * 1e-9f;
  if (age > impl.poseTimeout)
    return impl.lost(
        PhDiagnostic::warning(std::format("The pose is {:.1f} s old.", age)));

  // The base under the tracked pose: pose = base * mount.
  constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;
  const PhQuaternionf mount =
      PhQuaternionf::fromEulerYXZ(impl.poseOnRobotRotation * kRadians);
  const PhQuaternionf turn =
      (pose->rotation.normalized() * mount.inverse()).normalized();
  const PhVector3f base = pose->position - turn * impl.poseOnRobot;
  const PhVector3f forward = turn * PhVector3f(0.0f, 0.0f, 1.0f);
  if (std::hypot(forward.x(), forward.z()) < 1e-3f)
    return impl.lost(PhDiagnostic::warning(
        "The base faces straight up or down: no heading on the floor."));

  impl.room =
      phClearance(*grid, {base.x(), base.z()}, {forward.x(), forward.z()},
                  impl.length, impl.width, impl.range, impl.unknownBlocks);
  impl.valid = true;
  std::string text = std::format(
      "Ahead {:.2f} m, behind {:.2f} m, left {:.2f} m, right {:.2f} m",
      impl.room.ahead, impl.room.behind, impl.room.left, impl.room.right);
  if (impl.room.inside > 0)
    impl.status.report(PhDiagnostic::warning(
        text + std::format("; {} cells under the robot", impl.room.inside)));
  else
    impl.status.report(PhDiagnostic::ok(text));
}

PH_REGISTRATION {
  PhType<PhClearanceComponent3d>("ClearanceComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Sensor")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "How much room a robot has on the floor each way, from a "
                 "map's occupancy grid and where the map has it: what an "
                 "obstacle stop slows and stops by.")
      .method("getGridSensorListStr",
              &PhClearanceComponent3d::getGridSensorListStr)
      .method("getPoseSensorListStr",
              &PhClearanceComponent3d::getPoseSensorListStr)
      .property("source", &PhClearanceComponent3d::getSource,
                &PhClearanceComponent3d::setSource)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The map and the pose: a SLAM asset, or anything with an "
            "OccupancyGrid and a Pose sensor.")
      .property("gridSensor", &PhClearanceComponent3d::getGridSensor,
                &PhClearanceComponent3d::setGridSensor)
      .meta("options_method", "getGridSensorListStr")
      .meta(PhMeta::Description,
            "Which occupancy grid, by name; empty is the first.")
      .property("poseSensor", &PhClearanceComponent3d::getPoseSensor,
                &PhClearanceComponent3d::setPoseSensor)
      .meta("options_method", "getPoseSensorListStr")
      .meta(PhMeta::Description, "Which pose, by name; empty is the first.")
      .property("poseOnRobot", &PhClearanceComponent3d::getPoseOnRobot,
                &PhClearanceComponent3d::setPoseOnRobot)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Where what the pose tracks sits on the base: x right, y up, z "
            "forward. For a SLAM asset, its Camera On Robot.")
      .property("poseOnRobotRotation",
                &PhClearanceComponent3d::getPoseOnRobotRotation,
                &PhClearanceComponent3d::setPoseOnRobotRotation)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "How it is turned on the base, as a node's rotation is (x tilts "
            "it down). For a SLAM asset, its Camera On Robot Rotation.")
      .property("length", &PhClearanceComponent3d::getLength,
                &PhClearanceComponent3d::setLength)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "The footprint's length along the base's heading, centred on "
            "the base.")
      .property("width", &PhClearanceComponent3d::getWidth,
                &PhClearanceComponent3d::setWidth)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description, "The footprint's width, centred on the base.")
      .property("range", &PhClearanceComponent3d::getRange,
                &PhClearanceComponent3d::setRange)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "How far it looks: the most any direction reads.")
      .property("unknownBlocks", &PhClearanceComponent3d::getUnknownBlocks,
                &PhClearanceComponent3d::setUnknownBlocks)
      .meta(PhMeta::Description,
            "Floor the map has not seen counts as in the way.")
      .property("poseTimeout", &PhClearanceComponent3d::getPoseTimeout,
                &PhClearanceComponent3d::setPoseTimeout)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "How old the pose may be and still count; older, not valid.")
      .readonly_property("ahead", &PhClearanceComponent3d::getAhead)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Room ahead of the footprint, in the lane it sweeps.")
      .readonly_property("behind", &PhClearanceComponent3d::getBehind)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Room behind it.")
      .readonly_property("left", &PhClearanceComponent3d::getLeft)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Room on its left.")
      .readonly_property("right", &PhClearanceComponent3d::getRight)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description, "Room on its right.")
      .readonly_property("nearest", &PhClearanceComponent3d::getNearest)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The nearest thing in the way, any direction, from the "
            "footprint's edge.")
      .readonly_property("inside", &PhClearanceComponent3d::getInside)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Occupied cells under the footprint.")
      .readonly_property("valid", &PhClearanceComponent3d::isValid)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "There is a map and a fresh pose: the room can be trusted.")
      .readonly_property("status", &PhClearanceComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The room each way, or why not known.");
}
