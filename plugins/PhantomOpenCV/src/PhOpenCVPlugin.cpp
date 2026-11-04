#include "PhOpenCVPlugin.hpp"
#include "PhCvCalibration.hpp"
#include "PhReflection.hpp"
#include <PhCalibrationServer.hpp>
#include <PhEngine.hpp>

struct PhOpenCVPlugin::Impl {
  bool initialized = false;
};

PhOpenCVPlugin::PhOpenCVPlugin() : _impl(std::make_unique<Impl>()) {}

PhOpenCVPlugin::~PhOpenCVPlugin() = default;

bool PhOpenCVPlugin::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  if (auto *server =
          PhEngine::getInstance().getSubsystem<PhCalibrationServer>())
    server->registerProvider(phCreateCvCalibrationProvider());
  return true;
}

void PhOpenCVPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server =
          PhEngine::getInstance().getSubsystem<PhCalibrationServer>())
    server->unregisterProvider("opencv");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhOpenCVPlugin>("OpenCVPlugin")
      .module("OpenCV")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOpenCVPlugin::initialize)
      .method("finalize", &PhOpenCVPlugin::finalize);
}
