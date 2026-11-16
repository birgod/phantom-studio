#include "PhOnnxRuntimePlugin.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <ml/PhMlServer.hpp>
#include <reflection/PhReflection.hpp>
#include "PhOnnxBackend.hpp"

#include <onnxruntime_c_api.h>

struct PhOnnxRuntimePlugin::Impl {
  bool initialized = false;
};

PhOnnxRuntimePlugin::PhOnnxRuntimePlugin() : _impl(std::make_unique<Impl>()) {}

PhOnnxRuntimePlugin::~PhOnnxRuntimePlugin() = default;

bool PhOnnxRuntimePlugin::initialize() {
  if (_impl->initialized)
    return false;
  // Another onnxruntime.dll than the one bundled -- System32's, which Windows
  // ML ships -- does not have this API: every call would be through null.
  if (!OrtGetApiBase()->GetApi(ORT_API_VERSION)) {
    PH_LOG_ERROR("ONNX Runtime {} is loaded, which lacks API version {}: "
                 "models will not run (is the plugin's onnxruntime library "
                 "missing from its bundle?)",
                 OrtGetApiBase()->GetVersionString(), ORT_API_VERSION);
    _impl->initialized = true;
    return true;
  }
  if (auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>())
    server->registerBackend(std::make_shared<PhOnnxBackend>());
  _impl->initialized = true;
  return true;
}

void PhOnnxRuntimePlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().findSubsystem<PhMlServer>())
    server->unregisterBackend("onnx");
  _impl->initialized = false;
}

PH_REGISTRATION {
  PhType<PhOnnxRuntimePlugin>("OnnxRuntimePlugin")
      .module("ONNXRuntime")
      .constructor<>()
      .base_class<PhPlugin>()
      .base_class<PhObject>()
      .method("initialize", &PhOnnxRuntimePlugin::initialize)
      .method("finalize", &PhOnnxRuntimePlugin::finalize);
}
