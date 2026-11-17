#include "scene/2d/components/PhPhysicsComponent2d.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "physics/PhPhysics2d.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/2d/PhNode2d.hpp"

#include <algorithm>
#include <cmath>

PhPhysicsComponent2d::PhPhysicsComponent2d() = default;
PhPhysicsComponent2d::~PhPhysicsComponent2d() = default;

void PhPhysicsComponent2d::authored(const char *property) {
  ++_physicsVersion;
  notifyPropertyChanged(property);
}

PhVector2f PhPhysicsComponent2d::worldPositionOf(const PhNode2d &node) {
  const PhMatrix4f world = node.getWorldMatrix();
  return {world(0, 3), world(1, 3)};
}

float PhPhysicsComponent2d::worldAngleOf(const PhNode2d &node) {
  const PhMatrix4f world = node.getWorldMatrix();
  return std::atan2(world(1, 0), world(0, 0));
}

struct PhPhysicsWorldComponent2d::Impl {
  std::string providerName;
  PhVector2f gravity{0.0f, -9.81f};
  float timeStep = 1.0f / 60.0f;
  int subSteps = 4;
  PhStatus status;
};

PhPhysicsWorldComponent2d::PhPhysicsWorldComponent2d()
    : _impl(std::make_unique<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Not playing.");
}
PhPhysicsWorldComponent2d::~PhPhysicsWorldComponent2d() = default;

const std::string &PhPhysicsWorldComponent2d::getProviderName() const {
  return _impl->providerName;
}

void PhPhysicsWorldComponent2d::setProviderName(const std::string &name) {
  if (_impl->providerName == name)
    return;
  _impl->providerName = name;
  authored("providerName");
}

std::string PhPhysicsWorldComponent2d::getProviderOptions() const {
  // The leading blank is the empty name: the first registered backend.
  std::string options;
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>())
    for (const auto &name :
         providers->getNames(std::string(PhPhysics2dProvider::kKind)))
      options += "\n" + name;
  return options;
}

PhVector2f PhPhysicsWorldComponent2d::getGravity() const {
  return _impl->gravity;
}

void PhPhysicsWorldComponent2d::setGravity(const PhVector2f &gravity) {
  if (_impl->gravity == gravity)
    return;
  _impl->gravity = gravity;
  authored("gravity");
}

float PhPhysicsWorldComponent2d::getTimeStep() const { return _impl->timeStep; }

void PhPhysicsWorldComponent2d::setTimeStep(float seconds) {
  seconds = std::clamp(seconds, 1.0f / 1000.0f, 1.0f / 10.0f);
  if (_impl->timeStep == seconds)
    return;
  _impl->timeStep = seconds;
  authored("timeStep");
}

int PhPhysicsWorldComponent2d::getSubSteps() const { return _impl->subSteps; }

void PhPhysicsWorldComponent2d::setSubSteps(int count) {
  count = std::clamp(count, 1, 32);
  if (_impl->subSteps == count)
    return;
  _impl->subSteps = count;
  authored("subSteps");
}

PhDiagnostic PhPhysicsWorldComponent2d::getStatus() const {
  return _impl->status.get();
}

void PhPhysicsWorldComponent2d::setStatus(PhDiagnostic status) {
  _impl->status.report(std::move(status));
}

PH_REGISTRATION {
  PhType<PhPhysicsComponent2d>("PhysicsComponent2d")
      .module("Scene2d")
      .base_class<PhComponent2d>();

  PhType<PhPhysicsWorldComponent2d>("PhysicsWorldComponent2d")
      .module("Scene2d")
      .constructor<>()
      .base_class<PhPhysicsComponent2d>()
      .type_meta(PhMeta::Unique, true)
      .type_meta(PhMeta::Description,
                 "The 2D physics world's settings: the backend, gravity and "
                 "step")
      .method("getProviderOptions",
              &PhPhysicsWorldComponent2d::getProviderOptions)
      .meta(PhMeta::ReadOnly, true)
      .property("providerName", &PhPhysicsWorldComponent2d::getProviderName,
                &PhPhysicsWorldComponent2d::setProviderName)
      .meta(PhMeta::ProviderKind, "physics2d")
      .meta("options_method", "getProviderOptions")
      .meta(PhMeta::Description,
            "The backend (\"box2d\"); empty is the first registered")
      .property("gravity", &PhPhysicsWorldComponent2d::getGravity,
                &PhPhysicsWorldComponent2d::setGravity)
      .meta(PhMeta::Description, "World units per second squared, y up")
      .property("timeStep", &PhPhysicsWorldComponent2d::getTimeStep,
                &PhPhysicsWorldComponent2d::setTimeStep)
      .meta(PhMeta::Min, 0.001)
      .meta(PhMeta::Max, 0.1)
      .meta(PhMeta::Step, 0.001)
      .meta(PhMeta::Decimals, 4)
      .meta(PhMeta::Description,
            "Seconds of one step; a frame steps as many as its time took")
      .property("subSteps", &PhPhysicsWorldComponent2d::getSubSteps,
                &PhPhysicsWorldComponent2d::setSubSteps)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, 32)
      .meta(PhMeta::Description,
            "Solver passes in one step: more is stiffer stacks and joints")
      .readonly_property("status", &PhPhysicsWorldComponent2d::getStatus)
      .meta(PhMeta::Transient, true);
}
