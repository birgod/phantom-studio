#include "scene/3d/components/physics/PhSimulatedImuComponent3d.hpp"

#include "core/PhObjectMeta.hpp"
#include "device/sensor/PhSensors.hpp"
#include "math/PhTransform.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/device/PhSensorSourceResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"
#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <cstdint>

namespace {

// A node's axes stated as a ROS frame's -- x forward, y left, z up -- the way
// the URDF importer placed the link (PhRosAxes in PhantomROS): the node's +z
// forward, its -x left, its +y up.
PhVector3f toRos(const PhVector3f &v) { return {v.z(), -v.x(), v.y()}; }

// An angular velocity is an axial vector: the two frames disagree on
// handedness, so it comes out negated too.
PhVector3f toRosAxial(const PhVector3f &v) { return -toRos(v); }

PhRigidBodyComponent3d *bodyOf(PhNode3d *node) {
  for (; node; node = node->parent())
    if (auto *body = node->getComponent<PhRigidBodyComponent3d>())
      return body;
  return nullptr;
}

// The gravity of the world the node simulates in: the nearest world among its
// ancestors, else the scene's default world (PhScene3d::physicsWorlds).
PhVector3f gravityOf(PhNode3d *node) {
  for (auto *at = node; at; at = at->parent())
    if (auto *world = at->getComponent<PhPhysicsWorldComponent3d>())
      return world->gravity();
  if (auto *scene = dynamic_cast<PhScene3d *>(node->scene())) {
    const auto worlds = scene->physicsWorlds();
    if (!worlds.empty())
      return worlds.front()->gravity();
  }
  return {0.0f, -9.80665f, 0.0f};
}

} // namespace

struct PhSimulatedImuComponent3d::Impl {
  PhRef<PhSensorSourceResource> device;
  std::string sensor;
  // The point's velocity at the last step and the step the physics took
  // before it: a step's write-back is the result of the step launched one
  // update earlier (PhSceneRuntime::tickSimulation).
  PhVector3f lastVelocity{0.0f, 0.0f, 0.0f};
  double lastDt = 0.0;
  bool hasLast = false;
  double simTime = 0.0;
  PhVector3f gyro{0.0f, 0.0f, 0.0f};
  PhVector3f accel{0.0f, 0.0f, 0.0f};
  int samples = 0;
  PhStatus status;

  void report(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }
};

PhSimulatedImuComponent3d::PhSimulatedImuComponent3d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
}

PhSimulatedImuComponent3d::~PhSimulatedImuComponent3d() = default;

PhRef<PhSensorSourceResource> PhSimulatedImuComponent3d::device() const {
  return _impl->device.shared();
}

void PhSimulatedImuComponent3d::setDevice(
    PhRef<PhSensorSourceResource> device) {
  if (_impl->device.shared() == device.shared())
    return;
  _impl->device = device.shared();
  notifyPropertyChanged("device");
}

const std::string &PhSimulatedImuComponent3d::sensor() const {
  return _impl->sensor;
}

void PhSimulatedImuComponent3d::setSensor(const std::string &name) {
  if (_impl->sensor == name)
    return;
  _impl->sensor = name;
  notifyPropertyChanged("sensor");
}

std::string PhSimulatedImuComponent3d::sensorOptions() const {
  auto *device = _impl->device.get();
  return device ? device->sensorOptionsOf(PhImuSensor::kKind) : std::string();
}

PhVector3f PhSimulatedImuComponent3d::gyro() const { return _impl->gyro; }

PhVector3f PhSimulatedImuComponent3d::accel() const { return _impl->accel; }

int PhSimulatedImuComponent3d::sampleCount() const { return _impl->samples; }

PhDiagnostic PhSimulatedImuComponent3d::status() const {
  return _impl->status.get();
}

void PhSimulatedImuComponent3d::onStart() {
  _impl->hasLast = false;
  _impl->lastDt = 0.0;
  _impl->simTime = 0.0;
  _impl->samples = 0;
}

void PhSimulatedImuComponent3d::onUpdate(double deltaTime) {
  Impl &impl = *_impl;
  const double stepDt = impl.lastDt;
  impl.lastDt = deltaTime;
  impl.simTime += deltaTime;

  auto *device = impl.device.get();
  PhNode3d *owner = node();
  if (!device || !owner)
    return impl.report(PhDiagnostic::info("Choose the simulated IMU."));
  if (!device->isSimulated())
    return impl.report(PhDiagnostic::warning(
        "The device is not simulated: its samples are its own."));
  const auto sensor = device->find<PhImuSensor>(impl.sensor);
  if (!sensor)
    return impl.report(PhDiagnostic::warning(
        "The device has no IMU " +
        (impl.sensor.empty() ? std::string("sensor.") : impl.sensor + ".")));
  auto *body = bodyOf(owner);
  if (!body)
    return impl.report(PhDiagnostic::warning(
        "Put this on a rigid body or under one: it measures that body."));

  // Where this point is and how fast it moves, in the world: the body's
  // velocity is its centre of mass's (PhPhysicsBodyWriteBack).
  const PhTransformf pose(owner->worldMatrix());
  const PhTransformf bodyPose(body->node()->worldMatrix());
  const PhVector3f inertia = body->inertiaDiagonal();
  // A derived mass distribution leaves the centre to the backend: taken at the
  // body's origin, the error is only the centripetal term of that offset.
  const bool explicitCenter =
      inertia.x() != 0.0f || inertia.y() != 0.0f || inertia.z() != 0.0f;
  const PhVector3f center =
      explicitCenter ? bodyPose.position() +
                           bodyPose.rotation().rotate(body->centerOfMass())
                     : bodyPose.position();
  const PhVector3f omega = body->angularVelocity();
  const PhVector3f velocity =
      body->linearVelocity() + omega.cross(pose.position() - center);

  // Specific force: what the point accelerates at, less gravity. Without a
  // previous step to compare with, the body is taken at rest.
  PhVector3f acceleration{0.0f, 0.0f, 0.0f};
  if (impl.hasLast && stepDt > 0.0)
    acceleration = (velocity - impl.lastVelocity) / static_cast<float>(stepDt);
  impl.lastVelocity = velocity;
  impl.hasLast = true;
  const PhVector3f force = acceleration - gravityOf(owner);

  const auto &rotation = pose.rotation();
  impl.gyro = toRosAxial(rotation.rotateInverse(omega));
  impl.accel = toRos(rotation.rotateInverse(force));

  PhImuFrame frame;
  frame.stamp.sequence = static_cast<uint64_t>(impl.samples);
  frame.stamp.deviceTimeNs = static_cast<int64_t>(impl.simTime * 1e9);
  frame.gyro = impl.gyro;
  frame.accel = impl.accel;
  frame.hasGyro = true;
  frame.hasAccel = true;
  sensor->publish(std::move(frame));
  ++impl.samples;
  impl.report(PhDiagnostic::ok("Measuring " + body->node()->name()));
}

PH_REGISTRATION {
  PhType<PhSimulatedImuComponent3d>("SimulatedImuComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::PresetCategory, "Physics")
      .type_meta(PhMeta::Unique)
      .type_meta(PhMeta::Description,
                 "Publishes the angular velocity and specific force of the "
                 "body this node rides on as a simulated IMU's samples: the "
                 "robot's IMU in simulation.")
      .method("sensorOptions", &PhSimulatedImuComponent3d::sensorOptions)
      .property("device", &PhSimulatedImuComponent3d::device,
                &PhSimulatedImuComponent3d::setDevice)
      .meta(PhMeta::NoLease)
      .meta(PhMeta::Description,
            "The simulated IMU to fill (a Simulated IMU asset).")
      .property("sensor", &PhSimulatedImuComponent3d::sensor,
                &PhSimulatedImuComponent3d::setSensor)
      .meta(PhMeta::OptionsMethod, "sensorOptions")
      .meta(PhMeta::Description,
            "Which of its IMU sensors; empty is the first.")
      .readonly_property("gyro", &PhSimulatedImuComponent3d::gyro)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The last angular velocity published, rad/s, about the node's "
            "axes as a ROS frame's (x forward, y left, z up).")
      .readonly_property("accel", &PhSimulatedImuComponent3d::accel)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The last specific force published, m/s^2 (+9.81 up at rest), "
            "along the node's axes as a ROS frame's (x forward, y left, z up).")
      .readonly_property("sampleCount", &PhSimulatedImuComponent3d::sampleCount)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Samples published since the scene started.")
      .readonly_property("status", &PhSimulatedImuComponent3d::status)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether it is measuring, or why not.");
}
