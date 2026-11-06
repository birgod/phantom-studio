#include "PhOpenCVPlugin.hpp"
#include "PhCvCalibration.hpp"
#include "PhCvFaces.hpp"
#include "PhReflection.hpp"
#include <PhCalibrationServer.hpp>
#include <PhEngine.hpp>
#include <PhFaceServer.hpp>
#include <PhPluginBundle.hpp>
#include <filesystem>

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
  if (auto *faces = PhEngine::getInstance().getSubsystem<PhFaceServer>()) {
    // The Haar cascade ships in the bundle's resources/.
    const std::string bundle =
        phBundleDirOf(reinterpret_cast<const void *>(&phCreateCvFaceProvider));
    faces->registerProvider(phCreateCvFaceProvider(
        bundle.empty()
            ? std::string()
            : (std::filesystem::path(bundle) / "resources").string()));
  }
  return true;
}

void PhOpenCVPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server =
          PhEngine::getInstance().getSubsystem<PhCalibrationServer>())
    server->unregisterProvider("opencv");
  // The steps the server holds are this module's code.
  if (auto *faces = PhEngine::getInstance().getSubsystem<PhFaceServer>())
    faces->unregisterProvider(kPhCvFaceProvider);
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
