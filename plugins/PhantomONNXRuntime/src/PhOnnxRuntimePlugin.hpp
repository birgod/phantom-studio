#pragma once

#include <core/PhObject.hpp>
#include <plugin/PhPlugin.hpp>

#include <memory>

// PhantomONNXRuntime: registers the ONNX Runtime backend (name "onnx") with
// PhProviderServer so graph inference nodes and model resources can run .onnx
// models. The onnxruntime SDK is confined to this plugin (no vendor dep in
// Core).
class PhOnnxRuntimePlugin : public PhPlugin, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOnnxRuntimePlugin();
  ~PhOnnxRuntimePlugin() override;

  PhOnnxRuntimePlugin(const PhOnnxRuntimePlugin &) = delete;
  PhOnnxRuntimePlugin &operator=(const PhOnnxRuntimePlugin &) = delete;
  PhOnnxRuntimePlugin(PhOnnxRuntimePlugin &&) = delete;
  PhOnnxRuntimePlugin &operator=(PhOnnxRuntimePlugin &&) = delete;

  bool initialize() override;
  void finalize() override;
};

PH_REGISTER_PLUGIN(PhOnnxRuntimePlugin)
