#include "scene/3d/components/physics/PhRigidBodyComponent3d.hpp"

#include "core/PhObjectMeta.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/PhPhysicsWriter3d.hpp"
#include "scene/3d/components/physics/PhCopyBodiesComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>

struct PhRigidBodyComponent3d::Impl {
  uint64_t authored = 0;
  PhPhysicsBodyMotion motionType = PhPhysicsBodyMotion::Dynamic;
  float mass = 1.0f;
  PhVector3f linearVelocity{0.0f, 0.0f, 0.0f};
  PhVector3f angularVelocity{0.0f, 0.0f, 0.0f};
  bool posedFromOutside = false;
  float gravityScale = 1.0f;
  uint32_t forceMask = 0;
  float linearDamping = 0.0f;
  float angularDamping = 0.0f;
  uint32_t lockFlags = 0;
  bool continuousCollision = false;
  bool sleepEnabled = true;
  bool startAsleep = false;
  std::vector<std::string> collisionExclusions;
  PhPhysicsFluidModel fluidModel = PhPhysicsFluidModel::Disabled;
  float buoyancyScale = 1.0f;
  float bluntDrag = 0.5f;
  float slenderDrag = 0.25f;
  float fluidAngularDrag = 1.5f;
  float kuttaLift = 1.0f;
  PhVector3f fluidSemiAxes{0.0f, 0.0f, 0.0f};
  PhVector3f fluidCenter{0.0f, 0.0f, 0.0f};
  PhQuaternionf fluidRotation{1.0f, 0.0f, 0.0f, 0.0f};
  PhRef<PhPhysicsSettingsResource> settings;
  float magnusLift = 1.0f;
  float fluidDensity = 0.0f;
  float fluidViscosity = 0.0f;
  PhVector3f centerOfMass{0.0f, 0.0f, 0.0f};
  PhVector3f inertiaDiagonal{0.0f, 0.0f, 0.0f};
  PhQuaternionf inertiaRotation{1.0f, 0.0f, 0.0f, 0.0f};
};

PhRigidBodyComponent3d::PhRigidBodyComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhRigidBodyComponent3d::~PhRigidBodyComponent3d() = default;

PhPhysicsBodyMotion PhRigidBodyComponent3d::motionType() const {
  return _impl->motionType;
}

void PhRigidBodyComponent3d::setMotionType(PhPhysicsBodyMotion motionType) {
  if (_impl->motionType == motionType)
    return;
  _impl->motionType = motionType;
  notifyPropertyChanged("motionType");
}

bool PhRigidBodyComponent3d::isPosedFromOutside() const {
  return _impl->posedFromOutside;
}

void PhRigidBodyComponent3d::setPosedFromOutside(bool posed) {
  if (_impl->posedFromOutside == posed)
    return;
  _impl->posedFromOutside = posed;
  ++_impl->authored;
  noteChange();
}

uint64_t PhRigidBodyComponent3d::authoredRevision() const {
  return _impl->authored;
}

void PhRigidBodyComponent3d::onPropertyChanged(std::string_view property,
                                               std::string_view above) {
  if (!above.empty() ||
      (property != "linearVelocity" && property != "angularVelocity"))
    ++_impl->authored;
  PhComponent3d::onPropertyChanged(property, above);
}

PhPhysicsBodyMotion PhRigidBodyComponent3d::effectiveMotionType() const {
  return _impl->posedFromOutside ? PhPhysicsBodyMotion::Kinematic
                                 : _impl->motionType;
}

uint32_t PhRigidBodyComponent3d::recordStride() const {
  return PhRecordedPlaces::PoseStride;
}

bool PhRigidBodyComponent3d::isSimulated() const {
  return effectiveMotionType() == PhPhysicsBodyMotion::Dynamic && node() &&
         !node()->getEnabledComponent<PhCopyBodiesComponent3d>();
}

PhCachedSimulation3d::Record
PhRigidBodyComponent3d::takeRecord(const PhMatrix4f &fromWorld) {
  if (!node())
    return {};
  const PhTransformf world(node()->worldMatrix());
  std::vector<int32_t> numbers;
  PhRecordedPlaces::addPose(
      numbers,
      PhRecordedPlaces::Pose{world.position(), world.rotation(), true}.in(
          fromWorld));
  return {PhRecordedPlaces::bytesOf(numbers), {}, 0};
}

void PhRigidBodyComponent3d::setReplayed(bool replayed) {
  setPosedFromOutside(replayed);
}

bool PhRigidBodyComponent3d::showRecord(const Replay &replay) {
  const PhRecordedPlaces::Pose pose = PhRecordedPlaces::poseAt(replay, 0);
  if (!pose.isThere || !node())
    return false;
  PhPhysicsWriter3d::place(*node(), PhTransformf(pose.position, pose.rotation));
  return true;
}

float PhRigidBodyComponent3d::mass() const { return _impl->mass; }

void PhRigidBodyComponent3d::setMass(float mass) {
  mass = std::max(0.0f, mass);
  if (_impl->mass == mass)
    return;
  _impl->mass = mass;
  notifyPropertyChanged("mass");
}

PhVector3f PhRigidBodyComponent3d::linearVelocity() const {
  return _impl->linearVelocity;
}

void PhRigidBodyComponent3d::setLinearVelocity(const PhVector3f &velocity) {
  if (_impl->linearVelocity == velocity)
    return;
  _impl->linearVelocity = velocity;
  notifyPropertyChanged("linearVelocity");
}

PhVector3f PhRigidBodyComponent3d::angularVelocity() const {
  return _impl->angularVelocity;
}

void PhRigidBodyComponent3d::setAngularVelocity(const PhVector3f &velocity) {
  if (_impl->angularVelocity == velocity)
    return;
  _impl->angularVelocity = velocity;
  notifyPropertyChanged("angularVelocity");
}

float PhRigidBodyComponent3d::gravityScale() const {
  return _impl->gravityScale;
}

void PhRigidBodyComponent3d::setGravityScale(float gravityScale) {
  if (_impl->gravityScale == gravityScale)
    return;
  _impl->gravityScale = gravityScale;
  notifyPropertyChanged("gravityScale");
}

uint32_t PhRigidBodyComponent3d::forceMask() const { return _impl->forceMask; }

void PhRigidBodyComponent3d::setForceMask(uint32_t mask) {
  if (_impl->forceMask == mask)
    return;
  _impl->forceMask = mask;
  notifyPropertyChanged("forceMask");
}

float PhRigidBodyComponent3d::linearDamping() const {
  return _impl->linearDamping;
}

void PhRigidBodyComponent3d::setLinearDamping(float damping) {
  damping = std::max(0.0f, damping);
  if (_impl->linearDamping == damping)
    return;
  _impl->linearDamping = damping;
  notifyPropertyChanged("linearDamping");
}

float PhRigidBodyComponent3d::angularDamping() const {
  return _impl->angularDamping;
}

void PhRigidBodyComponent3d::setAngularDamping(float damping) {
  damping = std::max(0.0f, damping);
  if (_impl->angularDamping == damping)
    return;
  _impl->angularDamping = damping;
  notifyPropertyChanged("angularDamping");
}

uint32_t PhRigidBodyComponent3d::lockFlags() const { return _impl->lockFlags; }

void PhRigidBodyComponent3d::setLockFlags(uint32_t flags) {
  constexpr uint32_t validFlags =
      phPhysicsLockBit(PhPhysicsLockFlag::PositionX) |
      phPhysicsLockBit(PhPhysicsLockFlag::PositionY) |
      phPhysicsLockBit(PhPhysicsLockFlag::PositionZ) |
      phPhysicsLockBit(PhPhysicsLockFlag::RotationX) |
      phPhysicsLockBit(PhPhysicsLockFlag::RotationY) |
      phPhysicsLockBit(PhPhysicsLockFlag::RotationZ);
  flags &= validFlags;
  if (_impl->lockFlags == flags)
    return;
  _impl->lockFlags = flags;
  notifyPropertyChanged("lockFlags");
}

bool PhRigidBodyComponent3d::continuousCollision() const {
  return _impl->continuousCollision;
}

void PhRigidBodyComponent3d::setContinuousCollision(bool enabled) {
  if (_impl->continuousCollision == enabled)
    return;
  _impl->continuousCollision = enabled;
  notifyPropertyChanged("continuousCollision");
}

bool PhRigidBodyComponent3d::startAsleep() const { return _impl->startAsleep; }

void PhRigidBodyComponent3d::setStartAsleep(bool asleep) {
  if (_impl->startAsleep == asleep)
    return;
  _impl->startAsleep = asleep;
  notifyPropertyChanged("startAsleep");
}

const std::vector<std::string> &
PhRigidBodyComponent3d::collisionExclusions() const {
  return _impl->collisionExclusions;
}

void PhRigidBodyComponent3d::setCollisionExclusions(
    std::vector<std::string> bodies) {
  _impl->collisionExclusions = std::move(bodies);
  notifyPropertyChanged("collisionExclusions");
}

bool PhRigidBodyComponent3d::sleepEnabled() const {
  return _impl->sleepEnabled;
}

void PhRigidBodyComponent3d::setSleepEnabled(bool enabled) {
  if (_impl->sleepEnabled == enabled)
    return;
  _impl->sleepEnabled = enabled;
  notifyPropertyChanged("sleepEnabled");
}

PhPhysicsFluidModel PhRigidBodyComponent3d::fluidModel() const {
  return _impl->fluidModel;
}

void PhRigidBodyComponent3d::setFluidModel(PhPhysicsFluidModel model) {
  if (_impl->fluidModel == model)
    return;
  _impl->fluidModel = model;
  notifyPropertyChanged("fluidModel");
}

float PhRigidBodyComponent3d::buoyancyScale() const {
  return _impl->buoyancyScale;
}

void PhRigidBodyComponent3d::setBuoyancyScale(float value) {
  value = std::max(0.0f, value);
  if (_impl->buoyancyScale == value)
    return;
  _impl->buoyancyScale = value;
  notifyPropertyChanged("buoyancyScale");
}

float PhRigidBodyComponent3d::bluntDrag() const { return _impl->bluntDrag; }

void PhRigidBodyComponent3d::setBluntDrag(float value) {
  value = std::max(0.0f, value);
  if (_impl->bluntDrag == value)
    return;
  _impl->bluntDrag = value;
  notifyPropertyChanged("bluntDrag");
}

float PhRigidBodyComponent3d::slenderDrag() const { return _impl->slenderDrag; }

void PhRigidBodyComponent3d::setSlenderDrag(float value) {
  value = std::max(0.0f, value);
  if (_impl->slenderDrag == value)
    return;
  _impl->slenderDrag = value;
  notifyPropertyChanged("slenderDrag");
}

float PhRigidBodyComponent3d::fluidAngularDrag() const {
  return _impl->fluidAngularDrag;
}

void PhRigidBodyComponent3d::setFluidAngularDrag(float value) {
  value = std::max(0.0f, value);
  if (_impl->fluidAngularDrag == value)
    return;
  _impl->fluidAngularDrag = value;
  notifyPropertyChanged("fluidAngularDrag");
}

PhVector3f PhRigidBodyComponent3d::fluidSemiAxes() const {
  return _impl->fluidSemiAxes;
}

void PhRigidBodyComponent3d::setFluidSemiAxes(const PhVector3f &semiAxes) {
  if (_impl->fluidSemiAxes == semiAxes)
    return;
  _impl->fluidSemiAxes = semiAxes;
  notifyPropertyChanged("fluidSemiAxes");
}

PhVector3f PhRigidBodyComponent3d::fluidCenter() const {
  return _impl->fluidCenter;
}

void PhRigidBodyComponent3d::setFluidCenter(const PhVector3f &center) {
  if (_impl->fluidCenter == center)
    return;
  _impl->fluidCenter = center;
  notifyPropertyChanged("fluidCenter");
}

PhQuaternionf PhRigidBodyComponent3d::fluidRotation() const {
  return _impl->fluidRotation;
}

void PhRigidBodyComponent3d::setFluidRotation(const PhQuaternionf &rotation) {
  _impl->fluidRotation = rotation;
  notifyPropertyChanged("fluidRotation");
}

PhRef<PhPhysicsSettingsResource> PhRigidBodyComponent3d::settings() const {
  return _impl->settings;
}

void PhRigidBodyComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

float PhRigidBodyComponent3d::kuttaLift() const { return _impl->kuttaLift; }

void PhRigidBodyComponent3d::setKuttaLift(float value) {
  value = std::max(0.0f, value);
  if (_impl->kuttaLift == value)
    return;
  _impl->kuttaLift = value;
  notifyPropertyChanged("kuttaLift");
}

float PhRigidBodyComponent3d::magnusLift() const { return _impl->magnusLift; }

void PhRigidBodyComponent3d::setMagnusLift(float value) {
  value = std::max(0.0f, value);
  if (_impl->magnusLift == value)
    return;
  _impl->magnusLift = value;
  notifyPropertyChanged("magnusLift");
}

float PhRigidBodyComponent3d::fluidDensity() const {
  return _impl->fluidDensity;
}

void PhRigidBodyComponent3d::setFluidDensity(float density) {
  density = std::max(0.0f, density);
  if (_impl->fluidDensity == density)
    return;
  _impl->fluidDensity = density;
  notifyPropertyChanged("fluidDensity");
}

float PhRigidBodyComponent3d::fluidViscosity() const {
  return _impl->fluidViscosity;
}

void PhRigidBodyComponent3d::setFluidViscosity(float viscosity) {
  viscosity = std::max(0.0f, viscosity);
  if (_impl->fluidViscosity == viscosity)
    return;
  _impl->fluidViscosity = viscosity;
  notifyPropertyChanged("fluidViscosity");
}

PhVector3f PhRigidBodyComponent3d::centerOfMass() const {
  return _impl->centerOfMass;
}

void PhRigidBodyComponent3d::setCenterOfMass(const PhVector3f &center) {
  if (_impl->centerOfMass == center)
    return;
  _impl->centerOfMass = center;
  notifyPropertyChanged("centerOfMass");
}

PhVector3f PhRigidBodyComponent3d::inertiaDiagonal() const {
  return _impl->inertiaDiagonal;
}

void PhRigidBodyComponent3d::setInertiaDiagonal(const PhVector3f &inertia) {
  if (_impl->inertiaDiagonal == inertia)
    return;
  _impl->inertiaDiagonal = inertia;
  notifyPropertyChanged("inertiaDiagonal");
}

PhQuaternionf PhRigidBodyComponent3d::inertiaRotation() const {
  return _impl->inertiaRotation;
}

void PhRigidBodyComponent3d::setInertiaRotation(const PhQuaternionf &rotation) {
  _impl->inertiaRotation = rotation;
  notifyPropertyChanged("inertiaRotation");
}

PH_REGISTRATION {
  PhEnum<PhPhysicsBodyMotion>("PhysicsBodyMotion")
      .module("Scene3d")
      .value("Static", PhPhysicsBodyMotion::Static)
      .value("Kinematic", PhPhysicsBodyMotion::Kinematic)
      .value("Dynamic", PhPhysicsBodyMotion::Dynamic);

  PhEnum<PhPhysicsFluidModel>("PhysicsFluidModel")
      .module("Scene3d")
      .value("Disabled", PhPhysicsFluidModel::Disabled)
      .value("Drag", PhPhysicsFluidModel::Drag)
      .value("Aerodynamic", PhPhysicsFluidModel::Aerodynamic);

  PhEnum<PhPhysicsLockFlag>("PhysicsLockFlag")
      .module("Scene3d")
      .value("None", PhPhysicsLockFlag::None)
      .value("PositionX", PhPhysicsLockFlag::PositionX)
      .value("PositionY", PhPhysicsLockFlag::PositionY)
      .value("PositionZ", PhPhysicsLockFlag::PositionZ)
      .value("RotationX", PhPhysicsLockFlag::RotationX)
      .value("RotationY", PhPhysicsLockFlag::RotationY)
      .value("RotationZ", PhPhysicsLockFlag::RotationZ);

  PhType<PhRigidBodyComponent3d>("RigidBodyComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::NodePreset, "Rigid Body")
      .typeMeta(PhMeta::PresetCategory, "Physics")
      .typeMeta(PhMeta::Unique)
      .property("motionType", &PhRigidBodyComponent3d::motionType,
                &PhRigidBodyComponent3d::setMotionType)
      .property("mass", &PhRigidBodyComponent3d::mass,
                &PhRigidBodyComponent3d::setMass)
      .property("centerOfMass", &PhRigidBodyComponent3d::centerOfMass,
                &PhRigidBodyComponent3d::setCenterOfMass)
      .property("inertiaDiagonal", &PhRigidBodyComponent3d::inertiaDiagonal,
                &PhRigidBodyComponent3d::setInertiaDiagonal)
      .property("inertiaRotation", &PhRigidBodyComponent3d::inertiaRotation,
                &PhRigidBodyComponent3d::setInertiaRotation)
      .property("linearVelocity", &PhRigidBodyComponent3d::linearVelocity,
                &PhRigidBodyComponent3d::setLinearVelocity)
      .property("angularVelocity", &PhRigidBodyComponent3d::angularVelocity,
                &PhRigidBodyComponent3d::setAngularVelocity)
      .property("gravityScale", &PhRigidBodyComponent3d::gravityScale,
                &PhRigidBodyComponent3d::setGravityScale)
      .property("forceMask", &PhRigidBodyComponent3d::forceMask,
                &PhRigidBodyComponent3d::setForceMask)
      .meta(PhMeta::RequiresFeature, "Forces")
      .meta(PhMeta::Description,
            "Which of the scene's Particle Forces move it while it is Dynamic, "
            "a bit for each group; 0 for none. They move a heavy one as fast "
            "as a light one, and turn it where they pull one side of it more "
            "than the other. A Kill switches its node off until the scene "
            "stops.")
      .property("linearDamping", &PhRigidBodyComponent3d::linearDamping,
                &PhRigidBodyComponent3d::setLinearDamping)
      .property("angularDamping", &PhRigidBodyComponent3d::angularDamping,
                &PhRigidBodyComponent3d::setAngularDamping)
      .property("lockFlags", &PhRigidBodyComponent3d::lockFlags,
                &PhRigidBodyComponent3d::setLockFlags)
      .meta(PhMeta::RequiresFeature, "AxisLocks")
      .property("continuousCollision",
                &PhRigidBodyComponent3d::continuousCollision,
                &PhRigidBodyComponent3d::setContinuousCollision)
      .meta(PhMeta::RequiresFeature, "ContinuousCollision")
      .property("sleepEnabled", &PhRigidBodyComponent3d::sleepEnabled,
                &PhRigidBodyComponent3d::setSleepEnabled)
      .meta(PhMeta::RequiresFeature, "Sleeping")
      .property("startAsleep", &PhRigidBodyComponent3d::startAsleep,
                &PhRigidBodyComponent3d::setStartAsleep)
      .meta(PhMeta::RequiresFeature, "Sleeping")
      .property("collisionExclusions",
                &PhRigidBodyComponent3d::collisionExclusions,
                &PhRigidBodyComponent3d::setCollisionExclusions)
      .property("fluidModel", &PhRigidBodyComponent3d::fluidModel,
                &PhRigidBodyComponent3d::setFluidModel)
      .property("buoyancyScale", &PhRigidBodyComponent3d::buoyancyScale,
                &PhRigidBodyComponent3d::setBuoyancyScale)
      .property("bluntDrag", &PhRigidBodyComponent3d::bluntDrag,
                &PhRigidBodyComponent3d::setBluntDrag)
      .property("slenderDrag", &PhRigidBodyComponent3d::slenderDrag,
                &PhRigidBodyComponent3d::setSlenderDrag)
      .property("fluidAngularDrag", &PhRigidBodyComponent3d::fluidAngularDrag,
                &PhRigidBodyComponent3d::setFluidAngularDrag)
      .property("kuttaLift", &PhRigidBodyComponent3d::kuttaLift,
                &PhRigidBodyComponent3d::setKuttaLift)
      .property("fluidSemiAxes", &PhRigidBodyComponent3d::fluidSemiAxes,
                &PhRigidBodyComponent3d::setFluidSemiAxes)
      .property("fluidCenter", &PhRigidBodyComponent3d::fluidCenter,
                &PhRigidBodyComponent3d::setFluidCenter)
      .property("fluidRotation", &PhRigidBodyComponent3d::fluidRotation,
                &PhRigidBodyComponent3d::setFluidRotation)
      .property("settings", &PhRigidBodyComponent3d::settings,
                &PhRigidBodyComponent3d::setSettings)
      .meta(PhMeta::NoLease)
      .property("magnusLift", &PhRigidBodyComponent3d::magnusLift,
                &PhRigidBodyComponent3d::setMagnusLift)
      .property("fluidDensity", &PhRigidBodyComponent3d::fluidDensity,
                &PhRigidBodyComponent3d::setFluidDensity)
      .property("fluidViscosity", &PhRigidBodyComponent3d::fluidViscosity,
                &PhRigidBodyComponent3d::setFluidViscosity);
}
