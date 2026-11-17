#include "PhOpenCVPlugin.hpp"

#include "reflection/PhReflection.hpp"
#include <PhEngine.hpp>
#include <core/PhProviderServer.hpp>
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
  if (auto *providers =
          PhEngine::getInstance().findSubsystem<PhProviderServer>()) {
    providers->add(phCreateCvCalibrationProvider());
    // The Haar cascade ships in the bundle's resources/.
    const std::string bundle =
        phBundleDirOf(reinterpret_cast<const void *>(&phCreateCvFaceProvider));
    providers->add(phCreateCvFaceProvider(
        bundle.empty()
            ? std::string()
            : (std::filesystem::path(bundle) / "resources").string()));
    providers->add(phCreateCvFlowProvider());
    providers->add(phCreateCvBoxProvider());
  }
  return true;
}

void PhOpenCVPlugin::finalize() {
  if (!_impl->initialized)
    return;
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
