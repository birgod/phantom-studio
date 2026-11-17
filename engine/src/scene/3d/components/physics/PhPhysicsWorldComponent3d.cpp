#include "scene/3d/components/physics/PhPhysicsWorldComponent3d.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "physics/PhPhysicsProvider.hpp"
#include "reflection/PhReflection.hpp"

struct PhPhysicsWorldComponent3d::Impl {
  PhVector3f gravity{0.0f, -9.80665f, 0.0f};
  int substeps = 1;
  bool deterministic = true;
  PhPhysicsCollisionFilterMode collisionFilterMode =
      PhPhysicsCollisionFilterMode::Mutual;
  float fluidDensity = 0.0f;
  float fluidViscosity = 0.0f;
  PhVector3f fluidVelocity{0.0f, 0.0f, 0.0f};
  std::string providerName;
  PhRef<PhPhysicsSettingsResource> settings;
};

PhPhysicsWorldComponent3d::PhPhysicsWorldComponent3d()
    : _impl(std::make_unique<Impl>()) {}

PhPhysicsWorldComponent3d::~PhPhysicsWorldComponent3d() = default;

PhVector3f PhPhysicsWorldComponent3d::getGravity() const {
  return _impl->gravity;
}

void PhPhysicsWorldComponent3d::setGravity(const PhVector3f &gravity) {
  if (_impl->gravity == gravity)
    return;
  _impl->gravity = gravity;
  notifyPropertyChanged("gravity");
}

int PhPhysicsWorldComponent3d::getSubsteps() const { return _impl->substeps; }

void PhPhysicsWorldComponent3d::setSubsteps(int substeps) {
  substeps = std::max(1, substeps);
  if (_impl->substeps == substeps)
    return;
  _impl->substeps = substeps;
  notifyPropertyChanged("substeps");
}

bool PhPhysicsWorldComponent3d::getDeterministic() const {
  return _impl->deterministic;
}

void PhPhysicsWorldComponent3d::setDeterministic(bool deterministic) {
  if (_impl->deterministic == deterministic)
    return;
  _impl->deterministic = deterministic;
  notifyPropertyChanged("deterministic");
}

PhPhysicsCollisionFilterMode
PhPhysicsWorldComponent3d::getCollisionFilterMode() const {
  return _impl->collisionFilterMode;
}

void PhPhysicsWorldComponent3d::setCollisionFilterMode(
    PhPhysicsCollisionFilterMode mode) {
  if (_impl->collisionFilterMode == mode)
    return;
  _impl->collisionFilterMode = mode;
  notifyPropertyChanged("collisionFilterMode");
}

float PhPhysicsWorldComponent3d::getFluidDensity() const {
  return _impl->fluidDensity;
}

void PhPhysicsWorldComponent3d::setFluidDensity(float density) {
  if (_impl->fluidDensity == density)
    return;
  _impl->fluidDensity = density;
  notifyPropertyChanged("fluidDensity");
}

float PhPhysicsWorldComponent3d::getFluidViscosity() const {
  return _impl->fluidViscosity;
}

void PhPhysicsWorldComponent3d::setFluidViscosity(float viscosity) {
  if (_impl->fluidViscosity == viscosity)
    return;
  _impl->fluidViscosity = viscosity;
  notifyPropertyChanged("fluidViscosity");
}

PhVector3f PhPhysicsWorldComponent3d::getFluidVelocity() const {
  return _impl->fluidVelocity;
}

void PhPhysicsWorldComponent3d::setFluidVelocity(const PhVector3f &velocity) {
  if (_impl->fluidVelocity == velocity)
    return;
  _impl->fluidVelocity = velocity;
  notifyPropertyChanged("fluidVelocity");
}

const std::string &PhPhysicsWorldComponent3d::getProviderName() const {
  return _impl->providerName;
}

void PhPhysicsWorldComponent3d::setProviderName(const std::string &name) {
  if (_impl->providerName == name)
    return;
  _impl->providerName = name;
  notifyPropertyChanged("providerName");
}

std::string PhPhysicsWorldComponent3d::getProviderOptions() const {
  // Newline-separated, not newline-terminated: a trailing one would show up as
  // an extra blank choice. The leading blank is deliberate -- it is the empty
  // provider name, meaning "follow the engine default".
  std::string options;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    for (const auto &name :
         providers->getNames(std::string(PhPhysicsProvider::kKind)))
      options += "\n" + name;
  return options;
}

PhRef<PhPhysicsSettingsResource>
PhPhysicsWorldComponent3d::getSettings() const {
  return _impl->settings;
}

void PhPhysicsWorldComponent3d::setSettings(
    PhRef<PhPhysicsSettingsResource> settings) {
  if (_impl->settings.get() == settings.get())
    return;
  _impl->settings = std::move(settings);
  notifyPropertyChanged("settings");
}

PH_REGISTRATION {
  PhEnum<PhPhysicsCollisionFilterMode>("PhysicsCollisionFilterMode")
      .module("Physics")
      .value("Mutual", PhPhysicsCollisionFilterMode::Mutual)
      .value("Either", PhPhysicsCollisionFilterMode::Either);
  PhType<PhPhysicsWorldComponent3d>("PhysicsWorldComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base_class<PhComponent3d>()
      .type_meta(PhMeta::NodePreset, "Physics World")
      .type_meta(PhMeta::PresetCategory, "Physics")
      .type_meta(PhMeta::Unique, true)
      .property("gravity", &PhPhysicsWorldComponent3d::getGravity,
                &PhPhysicsWorldComponent3d::setGravity)
      .property("substeps", &PhPhysicsWorldComponent3d::getSubsteps,
                &PhPhysicsWorldComponent3d::setSubsteps)
      .property("deterministic", &PhPhysicsWorldComponent3d::getDeterministic,
                &PhPhysicsWorldComponent3d::setDeterministic)
      .property("collisionFilterMode",
                &PhPhysicsWorldComponent3d::getCollisionFilterMode,
                &PhPhysicsWorldComponent3d::setCollisionFilterMode)
      .property("fluidDensity", &PhPhysicsWorldComponent3d::getFluidDensity,
                &PhPhysicsWorldComponent3d::setFluidDensity)
      .property("fluidViscosity", &PhPhysicsWorldComponent3d::getFluidViscosity,
                &PhPhysicsWorldComponent3d::setFluidViscosity)
      .property("fluidVelocity", &PhPhysicsWorldComponent3d::getFluidVelocity,
                &PhPhysicsWorldComponent3d::setFluidVelocity)
      .method("getProviderOptions",
              &PhPhysicsWorldComponent3d::getProviderOptions)
      .property("providerName", &PhPhysicsWorldComponent3d::getProviderName,
                &PhPhysicsWorldComponent3d::setProviderName)
      .meta(PhMeta::ProviderKind, "physics")
      .meta("options_method", "getProviderOptions")
      .property("settings", &PhPhysicsWorldComponent3d::getSettings,
                &PhPhysicsWorldComponent3d::setSettings)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Owned, PhVariant(true));
}
