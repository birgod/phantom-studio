#include "PhOpenCVPlugin.hpp"

#include "reflection/PhReflection.hpp"
#include <PhEngine.hpp>
#include <calibration/PhCalibrationServer.hpp>
#include <cv/PhBoxTrackingServer.hpp>
#include <cv/PhFaceServer.hpp>
#include <cv/PhOpticalFlowServer.hpp>
#include <plugin/PhPluginBundle.hpp>
#include "PhCvBoxTracking.hpp"
#include "PhCvCalibration.hpp"
#include "PhCvFaces.hpp"
#include "PhCvOpticalFlow.hpp"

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
          PhEngine::getInstance().findSubsystem<PhCalibrationServer>())
    server->registerProvider(phCreateCvCalibrationProvider());
  if (auto *faces = PhEngine::getInstance().findSubsystem<PhFaceServer>()) {
    // The Haar cascade ships in the bundle's resources/.
    const std::string bundle =
        phBundleDirOf(reinterpret_cast<const void *>(&phCreateCvFaceProvider));
    faces->registerProvider(phCreateCvFaceProvider(
        bundle.empty()
            ? std::string()
            : (std::filesystem::path(bundle) / "resources").string()));
  }
  if (auto *flow = PhEngine::getInstance().findSubsystem<PhOpticalFlowServer>())
    flow->registerProvider(phCreateCvFlowProvider());
  if (auto *boxes =
          PhEngine::getInstance().findSubsystem<PhBoxTrackingServer>())
    boxes->registerProvider(phCreateCvBoxProvider());
  return true;
}

void PhOpenCVPlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server =
          PhEngine::getInstance().findSubsystem<PhCalibrationServer>())
    server->unregisterProvider("opencv");
  // The steps the server holds are this module's code.
  if (auto *faces = PhEngine::getInstance().findSubsystem<PhFaceServer>())
    faces->unregisterProvider(kPhCvFaceProvider);
  if (auto *flow = PhEngine::getInstance().findSubsystem<PhOpticalFlowServer>())
    flow->unregisterProvider(kPhCvFlowProvider);
  if (auto *boxes =
          PhEngine::getInstance().findSubsystem<PhBoxTrackingServer>())
    boxes->unregisterProvider(kPhCvBoxProvider);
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
