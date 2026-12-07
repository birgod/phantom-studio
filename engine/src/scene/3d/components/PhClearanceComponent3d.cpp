#include "scene/3d/components/PhClearanceComponent3d.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhPointCloud.hpp"
#include "cv/PhObjects3d.hpp"
#include "cv/PhOccupancyGrid.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "device/sensor/PhSensors.hpp"
#include "math/PhQuaternion.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <vector>

namespace {
// Every fourth pixel each way: at the D435i's 424 x 240, about 6,000 points,
// 2 cm apart at 1.5 m -- under a grid cell.
constexpr int kDepthStride = 4;
// The floor the depth sees is taken within this of the map's, metres.
constexpr float kFloorSearch = 0.15f;
} // namespace

struct PhClearanceComponent3d::Impl {
  PhRef<PhSensorSourceResource> source;
  std::string gridSensor, poseSensor;
  PhRef<PhSensorSourceResource> depthSource;
  std::string depthSensor;
  float obstacleLow = PhOccupancyOptions{}.obstacleLow;
  float obstacleHigh = PhOccupancyOptions{}.obstacleHigh;
  float liveRange = 1.5f;
  float liveMemory = 30.0f;
  PhLiveOccupancy memory;
  int64_t lastDepthNs = -1;
  float floor = 0.0f;
  bool floorSeen = false;
  float floorTilt = 0.0f; // degrees, the floor plane as the pose puts it
  PhVector3f poseOnRobot = PhVector3f::Zero();
  PhVector3f poseOnRobotRotation = PhVector3f::Zero();
  float length = 0.3f;
  float width = 0.25f;
  float range = 2.0f;
  bool unknownBlocks = false;
  float poseTimeout = 0.5f;

  PhClearance room;
  std::shared_ptr<const PhOccupancyGridFrame> measured;
  PhVector2f basePosition = PhVector2f(0.0f, 0.0f);
  PhVector2f baseHeading = PhVector2f(0.0f, 1.0f);
  PhLiveCells liveCells;
  bool live = false;
  bool valid = false;
  PhStatus status;

  void lost(PhDiagnostic why) {
    valid = false;
    live = false;
    liveCells = PhLiveCells{};
    room = PhClearance{};
    measured.reset();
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

PhRef<PhSensorSourceResource> PhClearanceComponent3d::getDepthSource() const {
  return _impl->depthSource.shared();
}

void PhClearanceComponent3d::setDepthSource(
    PhRef<PhSensorSourceResource> source) {
  if (_impl->depthSource.shared() == source.shared())
    return;
  _impl->depthSource = source.shared();
  notifyPropertyChanged("depthSource");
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
PH_CLEARANCE_TEXT(getDepthSensor, setDepthSensor, depthSensor, "depthSensor")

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

std::string PhClearanceComponent3d::getDepthSensorListStr() const {
  auto *source = _impl->depthSource.get();
  return source ? source->getSensorListStr(PhDepthFrame::kKind) : std::string();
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
PH_CLEARANCE_VALUE(float, getObstacleLow, setObstacleLow, obstacleLow,
                   "obstacleLow", value)
PH_CLEARANCE_VALUE(float, getObstacleHigh, setObstacleHigh, obstacleHigh,
                   "obstacleHigh", value)
PH_CLEARANCE_VALUE(float, getLiveRange, setLiveRange, liveRange, "liveRange",
                   std::max(0.0f, value))
PH_CLEARANCE_VALUE(float, getLiveMemory, setLiveMemory, liveMemory,
                   "liveMemory", std::max(0.0f, value))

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
float PhClearanceComponent3d::getTurn() const { return _impl->room.turn; }
int PhClearanceComponent3d::getInside() const { return _impl->room.inside; }
bool PhClearanceComponent3d::isLive() const { return _impl->live; }
int PhClearanceComponent3d::getLiveOccupied() const {
  return _impl->liveCells.occupied;
}
int PhClearanceComponent3d::getLiveFreed() const {
  return _impl->liveCells.freed;
}
bool PhClearanceComponent3d::isValid() const { return _impl->valid; }

PhDiagnostic PhClearanceComponent3d::getStatus() const {
  return _impl->status.get();
}

std::shared_ptr<const PhOccupancyGridFrame>
PhClearanceComponent3d::getGrid() const {
  return _impl->measured;
}

PhVector2f PhClearanceComponent3d::getBasePosition() const {
  return _impl->basePosition;
}

PhVector2f PhClearanceComponent3d::getBaseHeading() const {
  return _impl->baseHeading;
}

void PhClearanceComponent3d::onStart() {
  _impl->memory.clear();
  _impl->lastDepthNs = -1;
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

  // What the camera has seen lately, over the map.
  std::shared_ptr<const PhOccupancyGridFrame> seen = grid;
  impl.live = false;
  impl.liveCells = PhLiveCells{};
  std::string liveText;
  if (auto *depthSource = impl.depthSource.get()) {
    const int64_t now = PhFrameStamp::now();
    const auto depthSensor = depthSource->find<PhDepthSensor>(impl.depthSensor);
    const auto depth = depthSensor ? depthSensor->latest() : nullptr;
    const float depthAge =
        depth ? (now - depth->stamp.hostTimeNs) * 1e-9f : 0.0f;
    if (!depth || !depth->depth)
      liveText = "; no depth yet";
    else if (depthAge > impl.poseTimeout)
      liveText = std::format("; the depth is {:.1f} s old", depthAge);
    else {
      impl.live = true;
      if (depth->stamp.hostTimeNs != impl.lastDepthNs) {
        impl.lastDepthNs = depth->stamp.hostTimeNs;
        PhDepthOps::PointCloudParams params;
        params.stride = kDepthStride;
        params.maxDepth = impl.liveRange;
        params.axes = PhSensorAxes::Scene;
        const PhPointCloud cloud =
            PhDepthOps::depthToPointCloud(*depth, params);
        std::vector<PhVector3f> points;
        points.reserve(cloud.getPointCount());
        const PhQuaternionf camera = pose->rotation.normalized();
        PhVector3f p;
        for (uint32_t k = 0; k < cloud.getPointCount(); ++k)
          if (cloud.readPosition(k, p))
            points.push_back(pose->position + camera * p);
        PhOccupancyOptions options;
        options.obstacleLow = impl.obstacleLow;
        options.obstacleHigh = impl.obstacleHigh;
        // The floor as the camera sees it now. The map's is found from
        // voxels and can be a few centimetres off, and the pose's tilt a
        // few degrees after a turn -- 8 cm at the depth's 1.5 m, enough to
        // put the far floor in the way. Heights are taken from the plane
        // the floor's points lie on, put at the map's floor.
        impl.floorSeen = false;
        impl.floorTilt = 0.0f;
        impl.floor = grid->floorY;
        bool levelled = false;
        if (const auto plane = phFloorPlane(points)) {
          const PhVector3f &n = plane->normal;
          const PhVector3f at = pose->position;
          const float under =
              (plane->distance - n.x() * at.x() - n.z() * at.z()) / n.y();
          if (std::abs(under - grid->floorY) <= kFloorSearch) {
            impl.floorSeen = levelled = true;
            impl.floor = under;
            impl.floorTilt = std::acos(std::clamp(n.y(), -1.0f, 1.0f)) *
                             180.0f / std::numbers::pi_v<float>;
            for (PhVector3f &p : points)
              p.y() = grid->floorY + n.dot(p) - plane->distance;
          }
        }
        if (!impl.floorSeen) {
          const auto floor = phFloorFromPoints(points, grid->floorY);
          impl.floorSeen = floor.has_value();
          impl.floor = floor.value_or(grid->floorY);
        }
        impl.memory.add(points, levelled ? grid->floorY : impl.floor,
                        grid->cellSize, options, depth->stamp.hostTimeNs);
      }
      liveText = std::format("; floor at {:.2f} m{}", impl.floor,
                             impl.floorSeen ? "" : " (the map's)");
      if (impl.floorTilt >= 0.05f)
        liveText += std::format(", tilted {:.1f} deg", impl.floorTilt);
    }
    const int64_t since = now - static_cast<int64_t>(impl.liveMemory * 1e9f);
    impl.memory.forget(since);
    auto overlaid = std::make_shared<PhOccupancyGridFrame>(*grid);
    impl.liveCells = impl.memory.overlay(*overlaid, since);
    seen = std::move(overlaid);
    liveText += std::format("; seen lately: {} cells in the way, {} cleared",
                            impl.liveCells.occupied, impl.liveCells.freed);
  }

  impl.room =
      phClearance(*seen, {base.x(), base.z()}, {forward.x(), forward.z()},
                  impl.length, impl.width, impl.range, impl.unknownBlocks);
  impl.measured = seen;
  impl.basePosition = PhVector2f(base.x(), base.z());
  impl.baseHeading = PhVector2f(forward.x(), forward.z()).normalized();
  impl.valid = true;
  std::string text = std::format(
      "Ahead {:.2f} m, behind {:.2f} m, left {:.2f} m, right {:.2f} m, turn "
      "{:.2f} m{}",
      impl.room.ahead, impl.room.behind, impl.room.left, impl.room.right,
      impl.room.turn, liveText);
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
      .property("depthSource", &PhClearanceComponent3d::getDepthSource,
                &PhClearanceComponent3d::setDepthSource)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "What the tracked camera sees now (for a SLAM asset, its "
            "camera), laid over the map near the robot: someone who just "
            "stepped in front, the floor where they no longer are. Empty: "
            "the map alone.")
      .property("depthSensor", &PhClearanceComponent3d::getDepthSensor,
                &PhClearanceComponent3d::setDepthSensor)
      .meta("options_method", "getDepthSensorListStr")
      .meta(PhMeta::Description, "Which depth, by name; empty is the first.")
      .property("obstacleLow", &PhClearanceComponent3d::getObstacleLow,
                &PhClearanceComponent3d::setObstacleLow)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Over the floor, what the depth sees from this high up is in the "
            "way: the SLAM asset's Obstacle Low.")
      .property("obstacleHigh", &PhClearanceComponent3d::getObstacleHigh,
                &PhClearanceComponent3d::setObstacleHigh)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "And up to this high (above, the robot passes under): the SLAM "
            "asset's Obstacle High.")
      .property("liveRange", &PhClearanceComponent3d::getLiveRange,
                &PhClearanceComponent3d::setLiveRange)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "How far along the view the depth is taken. Near the robot a "
            "map's small tilt does not yet lift the floor into the way.")
      .property("liveMemory", &PhClearanceComponent3d::getLiveMemory,
                &PhClearanceComponent3d::setLiveMemory)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Description,
            "How long what the depth saw of a cell counts over the map. The "
            "camera does not see the floor just in front of the robot: "
            "walking on, what it saw there a moment ago is what counts.")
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
      .readonly_property("turn", &PhClearanceComponent3d::getTurn)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Room to turn on the spot: from the circle the footprint's "
            "corners sweep to the nearest thing in the way.")
      .readonly_property("inside", &PhClearanceComponent3d::getInside)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Occupied cells under the footprint.")
      .readonly_property("live", &PhClearanceComponent3d::isLive)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "The depth is coming: what it saw lately is laid over the map.")
      .readonly_property("liveOccupied",
                         &PhClearanceComponent3d::getLiveOccupied)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Cells the depth saw in the way lately that the map has not.")
      .readonly_property("liveFreed", &PhClearanceComponent3d::getLiveFreed)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Cells the map has in the way that the depth saw free lately.")
      .readonly_property("valid", &PhClearanceComponent3d::isValid)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "There is a map and a fresh pose: the room can be trusted.")
      .readonly_property("status", &PhClearanceComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The room each way, or why not known.");
}
