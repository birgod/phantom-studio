#include "PhOnnxRuntimePlugin.hpp"
#include "PhOnnxBackend.hpp"
#include <PhEngine.hpp>
#include <PhMlServer.hpp>
#include <PhReflection.hpp>

struct PhOnnxRuntimePlugin::Impl {
  bool initialized = false;
};

PhOnnxRuntimePlugin::PhOnnxRuntimePlugin() : _impl(std::make_unique<Impl>()) {}

PhOnnxRuntimePlugin::~PhOnnxRuntimePlugin() = default;

bool PhOnnxRuntimePlugin::initialize() {
  if (_impl->initialized)
    return false;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhMlServer>())
    server->registerBackend(std::make_shared<PhOnnxBackend>());
  _impl->initialized = true;
  return true;
}

void PhOnnxRuntimePlugin::finalize() {
  if (!_impl->initialized)
    return;
  if (auto *server = PhEngine::getInstance().getSubsystem<PhMlServer>())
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
