#include "scene/3d/components/PhLegOdometryComponent3d.hpp"

#include "device/actuator/PhActuator.hpp"
#include "device/sensor/PhSensors.hpp"
#include "kinematics/PhLegOdometry.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhKinematics3d.hpp"
#include "scene/3d/PhNode3d.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <sstream>

namespace {

// A node's axes stated as a ROS frame's -- x forward, y left, z up -- the way
// the URDF importer placed the link (PhRosAxes in PhantomROS): the node's +z
// forward, its -x left, its +y up. And back.
PhVector3d toRos(const PhVector3d &v) { return {v.z(), -v.x(), v.y()}; }
PhVector3d fromRos(const PhVector3d &v) { return {-v.y(), v.z(), v.x()}; }

// A turn in ROS axes in the scene's: the frames differ in handedness, so its
// axis is an axial vector and comes out negated.
PhQuaterniond fromRos(const PhQuaterniond &q) {
  const PhVector3d axis = -fromRos(PhVector3d(q.x(), q.y(), q.z()));
  return {q.w(), axis.x(), axis.y(), axis.z()};
}
PhQuaterniond toRos(const PhQuaterniond &q) {
  const PhVector3d axis = -toRos(PhVector3d(q.x(), q.y(), q.z()));
  return {q.w(), axis.x(), axis.y(), axis.z()};
}

std::vector<std::string> words(const std::string &text) {
  std::istringstream in(text);
  std::vector<std::string> out;
  for (std::string word; in >> word;)
    out.push_back(word);
  return out;
}

// The sample's time: the device's clock when it has one.
int64_t timeOf(const PhSensorStamp &stamp) {
  return stamp.deviceTimeNs != 0 ? stamp.deviceTimeNs : stamp.hostTimeNs;
}

} // namespace

struct PhLegOdometryComponent3d::Impl {
  PhRef<PhSensorSourceResource> device, imu, output;
  std::string imuSensor;
  std::string baseLink = "base_link";
  std::string feetNames = "FL_foot FR_foot RL_foot RR_foot";

  PhLegOdometry odometry;
  // The kinematics under the node, built at the start and again when the
  // links asked for change.
  PhKinematicModel model;
  bool built = false;
  int base = -1;
  std::vector<int> feet;
  std::vector<int> coordinate; // per joint, -1 when fixed
  std::string unknown;         // links asked for that are not there

  uint64_t imuCount = 0;
  int64_t lastImuNs = 0;
  bool hasImu = false;
  uint64_t published = 0;
  PhStatus status;

  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  void restart() {
    odometry.reset();
    imuCount = 0;
    lastImuNs = 0;
    hasImu = false;
  }
};

PhLegOdometryComponent3d::PhLegOdometryComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhLegOdometryComponent3d::~PhLegOdometryComponent3d() = default;

#define PH_LEG_ODOMETRY_REF(Get, Set, field, name)                             \
  PhRef<PhSensorSourceResource> PhLegOdometryComponent3d::Get() const {        \
    return _impl->field.shared();                                              \
  }                                                                            \
  void PhLegOdometryComponent3d::Set(PhRef<PhSensorSourceResource> value) {    \
    if (_impl->field.shared() == value.shared())                               \
      return;                                                                  \
    _impl->field = value.shared();                                             \
    notifyPropertyChanged(name);                                               \
  }

PH_LEG_ODOMETRY_REF(getDevice, setDevice, device, "device")
PH_LEG_ODOMETRY_REF(getImu, setImu, imu, "imu")
PH_LEG_ODOMETRY_REF(getOutput, setOutput, output, "output")

#undef PH_LEG_ODOMETRY_REF

const std::string &PhLegOdometryComponent3d::getImuSensor() const {
  return _impl->imuSensor;
}

void PhLegOdometryComponent3d::setImuSensor(const std::string &name) {
  if (_impl->imuSensor == name)
    return;
  _impl->imuSensor = name;
  _impl->imuCount = 0;
  _impl->hasImu = false;
  notifyPropertyChanged("imuSensor");
}

std::string PhLegOdometryComponent3d::getImuSensorListStr() const {
  auto *imu = _impl->imu.get();
  return imu ? imu->getSensorListStr(PhImuSensor::kKind) : std::string();
}

const std::string &PhLegOdometryComponent3d::getBaseLink() const {
  return _impl->baseLink;
}

void PhLegOdometryComponent3d::setBaseLink(const std::string &name) {
  if (_impl->baseLink == name)
    return;
  _impl->baseLink = name;
  _impl->built = false;
  notifyPropertyChanged("baseLink");
}

const std::string &PhLegOdometryComponent3d::getFeet() const {
  return _impl->feetNames;
}

void PhLegOdometryComponent3d::setFeet(const std::string &names) {
  if (_impl->feetNames == names)
    return;
  _impl->feetNames = names;
  _impl->built = false;
  notifyPropertyChanged("feet");
}

double PhLegOdometryComponent3d::getContactBand() const {
  return _impl->odometry.contactBand;
}

void PhLegOdometryComponent3d::setContactBand(double band) {
  band = std::max(0.0, band);
  if (_impl->odometry.contactBand == band)
    return;
  _impl->odometry.contactBand = band;
  notifyPropertyChanged("contactBand");
}

double PhLegOdometryComponent3d::getSlipSpeed() const {
  return _impl->odometry.slipSpeed;
}

void PhLegOdometryComponent3d::setSlipSpeed(double speed) {
  speed = std::max(0.0, speed);
  if (_impl->odometry.slipSpeed == speed)
    return;
  _impl->odometry.slipSpeed = speed;
  notifyPropertyChanged("slipSpeed");
}

double PhLegOdometryComponent3d::getFootRadius() const {
  return _impl->odometry.footRadius;
}

void PhLegOdometryComponent3d::setFootRadius(double radius) {
  radius = std::max(0.0, radius);
  if (_impl->odometry.footRadius == radius)
    return;
  _impl->odometry.footRadius = radius;
  notifyPropertyChanged("footRadius");
}

void PhLegOdometryComponent3d::reset() {
  const PhLegOdometry kept = _impl->odometry;
  _impl->restart();
  _impl->odometry.contactBand = kept.contactBand;
  _impl->odometry.slipSpeed = kept.slipSpeed;
  _impl->odometry.footRadius = kept.footRadius;
}

PhVector3f PhLegOdometryComponent3d::getPosition() const {
  const PhVector3d &p = _impl->odometry.position();
  return {float(p.x()), float(p.y()), float(p.z())};
}

double PhLegOdometryComponent3d::getYaw() const {
  return _impl->odometry.yaw() * 180.0 / std::numbers::pi;
}

int PhLegOdometryComponent3d::getStance() const {
  return _impl->odometry.stance();
}

double PhLegOdometryComponent3d::getTravelled() const {
  return _impl->odometry.travelled();
}

PhDiagnostic PhLegOdometryComponent3d::getStatus() const {
  return _impl->status.get();
}

void PhLegOdometryComponent3d::onStart() {
  _impl->built = false;
  reset();
}

void PhLegOdometryComponent3d::onUpdate(double deltaTime) {
  Impl &impl = *_impl;
  PhNode3d *node = getNode();
  if (!node)
    return;

  if (!impl.built) {
    impl.model = phKinematicModelOf(*node);
    impl.base = impl.model.findLink(impl.baseLink);
    impl.feet.clear();
    std::string &unknown = impl.unknown;
    unknown.clear();
    for (const std::string &name : words(impl.feetNames)) {
      const int link = impl.model.findLink(name);
      if (link < 0)
        unknown += (unknown.empty() ? "" : ", ") + name;
      impl.feet.push_back(link);
    }
    impl.coordinate = impl.model.coordinateIndices();
    impl.built = true;
    if (impl.base < 0 && !impl.baseLink.empty())
      unknown = impl.baseLink + (unknown.empty() ? "" : ", " + unknown);
    if (!unknown.empty())
      impl.feet.clear();
  }
  if (!impl.unknown.empty())
    return impl.report(
        PhDiagnostic::warning("No link " + impl.unknown + " under this node."));
  if (impl.feet.empty())
    return impl.report(PhDiagnostic::info("Name the feet."));

  auto *device = impl.device.get();
  auto *imu = impl.imu.get();
  auto *output = impl.output.get();
  if (!device || !imu || !output)
    return impl.report(PhDiagnostic::info(
        "Choose the robot's device, its IMU and the Odometry to fill."));
  const auto imuSensor = imu->find<PhImuSensor>(impl.imuSensor);
  if (!imuSensor)
    return impl.report(PhDiagnostic::warning("The IMU device has no IMU " +
                                             impl.imuSensor + "."));
  const auto pose = output->find<PhPoseSensor>();
  if (!pose)
    return impl.report(PhDiagnostic::warning("The output has no Pose sensor."));

  // Every IMU sample since the last look, in order: the heading is their sum.
  const uint64_t count = imuSensor->frameCount();
  for (const auto &sample : imuSensor->since(impl.imuCount)) {
    if (!sample->hasGyro || !sample->hasAccel)
      continue;
    const int64_t at = timeOf(sample->stamp);
    if (impl.hasImu && at <= impl.lastImuNs)
      continue; // seen already
    const double dt = impl.hasImu ? (at - impl.lastImuNs) * 1e-9 : 0.0;
    impl.lastImuNs = at;
    impl.hasImu = true;
    if (dt <= 0.0 || dt > 0.1)
      continue; // the first, or after a gap: nothing to integrate over
    const PhVector3f &g = sample->gyro, &a = sample->accel;
    impl.odometry.addImu(PhVector3d(g.x(), g.y(), g.z()),
                         PhVector3d(a.x(), a.y(), a.z()), dt);
  }
  impl.imuCount = count;
  if (!impl.odometry.valid())
    return impl.report(PhDiagnostic::info("Waiting for the IMU."));

  // The joints where the device has them, the feet through the kinematics.
  std::vector<double> coordinates(impl.model.coordinateCount(), 0.0);
  for (size_t j = 0; j < impl.model.joints.size(); ++j) {
    const PhKinematicJoint &joint = impl.model.joints[j];
    if (impl.coordinate[j] < 0)
      continue;
    const auto actuator = device->findActuator(joint.name);
    if (!actuator || !actuator->hasFeedback())
      return impl.report(PhDiagnostic::warning("Waiting for " + joint.name +
                                               " from the device."));
    coordinates[impl.coordinate[j]] = actuator->feedback();
  }
  const auto links = impl.model.forward(coordinates);
  const PhKinematicPose base =
      impl.base >= 0 ? links[impl.base] : PhKinematicPose();
  const PhKinematicPose toBase = base.inverse();
  std::vector<PhVector3d> feet;
  std::vector<PhQuaterniond> turns;
  for (const int foot : impl.feet) {
    const PhKinematicPose inBase = toBase * links[foot];
    feet.push_back(toRos(inBase.position));
    turns.push_back(toRos(inBase.rotation));
  }
  impl.odometry.addFeet(feet, deltaTime, turns);

  PhPoseFrame frame;
  frame.stamp.sequence = impl.published++;
  frame.stamp.deviceTimeNs = impl.lastImuNs;
  const PhVector3d at = fromRos(impl.odometry.position());
  const PhQuaterniond turn = fromRos(impl.odometry.rotation());
  frame.position = PhVector3f(float(at.x()), float(at.y()), float(at.z()));
  frame.rotation = PhQuaternionf(float(turn.w()), float(turn.x()),
                                 float(turn.y()), float(turn.z()));
  pose->publish(std::move(frame));

  std::ostringstream text;
  text.precision(2);
  text << std::fixed << impl.odometry.stance() << " feet standing, "
       << impl.odometry.travelled() << " m walked";
  impl.report(PhDiagnostic::ok(text.str()));
}

PH_REGISTRATION {
  PhType<PhLegOdometryComponent3d>("LegOdometryComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Kinematics")
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "Where a walking robot has gone, from its joints and its "
                 "IMU: the feet that stand do not move. Published as an "
                 "Odometry asset's pose, for SLAM.")
      .method("reset", &PhLegOdometryComponent3d::reset)
      .meta(PhMeta::Description, "Starts again: the pose back to zero.")
      .method("getImuSensorListStr",
              &PhLegOdometryComponent3d::getImuSensorListStr)
      .property("device", &PhLegOdometryComponent3d::getDevice,
                &PhLegOdometryComponent3d::setDevice)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Whose actuators report the joints, by the joints' names: the "
            "robot's device (the Robot Supervisor, or the simulated one).")
      .property("imu", &PhLegOdometryComponent3d::getImu,
                &PhLegOdometryComponent3d::setImu)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The body IMU, on the base link: gyro and specific force along "
            "its axes as a ROS frame's.")
      .property("imuSensor", &PhLegOdometryComponent3d::getImuSensor,
                &PhLegOdometryComponent3d::setImuSensor)
      .meta("options_method", "getImuSensorListStr")
      .meta(PhMeta::Description,
            "Which of its IMU sensors; empty is the first.")
      .property("output", &PhLegOdometryComponent3d::getOutput,
                &PhLegOdometryComponent3d::setOutput)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "Where the pose goes: an Odometry asset, its Pose sensor.")
      .property("baseLink", &PhLegOdometryComponent3d::getBaseLink,
                &PhLegOdometryComponent3d::setBaseLink)
      .meta(PhMeta::Description,
            "The link whose pose this is, the one the IMU rides on; empty is "
            "this node.")
      .property("feet", &PhLegOdometryComponent3d::getFeet,
                &PhLegOdometryComponent3d::setFeet)
      .meta(PhMeta::Description,
            "The links that touch the ground, by name, spaces between.")
      .property("contactBand", &PhLegOdometryComponent3d::getContactBand,
                &PhLegOdometryComponent3d::setContactBand)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "How far above the lowest foot another still counts as standing.")
      .meta(PhMeta::Min, 0.0)
      .property("slipSpeed", &PhLegOdometryComponent3d::getSlipSpeed,
                &PhLegOdometryComponent3d::setSlipSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Description,
            "How fast a foot may move against the lowest standing one and "
            "still count as standing, m/s: a swinging foot passes close to "
            "the ground.")
      .meta(PhMeta::Min, 0.0)
      .property("footRadius", &PhLegOdometryComponent3d::getFootRadius,
                &PhLegOdometryComponent3d::setFootRadius)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "The radius of a round foot, m, about the foot link's origin: it "
            "rolls on the ground as the leg turns. 0: a point.")
      .meta(PhMeta::Min, 0.0)
      .readonly_property("position", &PhLegOdometryComponent3d::getPosition)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Where the base is in the odometry frame, in ROS axes (x the way "
            "it faced at the start, z up).")
      .readonly_property("yaw", &PhLegOdometryComponent3d::getYaw)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Unit, "deg")
      .meta(PhMeta::Description,
            "Its heading from the way it faced at the start, left positive.")
      .readonly_property("stance", &PhLegOdometryComponent3d::getStance)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "The feet counted as standing.")
      .readonly_property("travelled", &PhLegOdometryComponent3d::getTravelled)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Distance walked since the start, m.")
      .readonly_property("status", &PhLegOdometryComponent3d::getStatus)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "Whether it is counting, or why not.");
}
