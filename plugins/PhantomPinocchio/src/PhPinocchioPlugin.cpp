#include "PhPinocchioPlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
#include "PhPinocchioKinematics.hpp"

bool PhPinocchioPlugin::initialize() {
  if (_initialized)
    return false;
  if (auto *providers = PhEngine::instance().findSubsystem<PhProviderServer>())
    providers->add(phCreatePinocchioKinematicsProvider());
  _initialized = true;
  return true;
}

void PhPinocchioPlugin::finalize() {
  if (!_initialized)
    return;
  // Its solvers are this module's code; the server destroys the ones it
  // handed out along with the provider.
  _initialized = false;
}
