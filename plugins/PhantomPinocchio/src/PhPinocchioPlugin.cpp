#include "PhPinocchioPlugin.hpp"

#include <PhEngine.hpp>
#include <kinematics/PhKinematicsServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhPinocchioKinematics.hpp"

bool PhPinocchioPlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *server =
          PhEngine::getInstance().findSubsystem<PhKinematicsServer>())
    server->registerProvider(phCreatePinocchioKinematicsProvider());
  _initialized = true;
  return true;
}

void PhPinocchioPlugin::finalize() {
  if (!_initialized)
    return;
  // Its solvers are this module's code; the server destroys the ones it
  // handed out along with the provider.
  if (auto *server =
          PhEngine::getInstance().findSubsystem<PhKinematicsServer>())
    server->unregisterProvider(kPhPinocchioProvider);
  _initialized = false;
}

PH_REGISTRATION {
  PhType<PhPinocchioPlugin>("PinocchioPlugin")
      .module("Pinocchio")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhPinocchioPlugin::initialize)
      .method("finalize", &PhPinocchioPlugin::finalize);
}
