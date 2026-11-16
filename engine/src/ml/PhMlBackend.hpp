#pragma once

#include "ml/PhMlTrainer.hpp"
#include "ml/PhMlTypes.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// A loaded, resident model instance. Owns the backend-native handle
// (Ort::Session / torch::jit::Module / LightGBM booster). run() is blocking;
// callers run it off-thread (PhAsyncGraphNode / worker). Sessions are created
// and destroyed on the same thread; run() may be called from a worker thread
// but a single session must not be run concurrently.
class PH_API PhMlSession {
public:
  virtual ~PhMlSession() = default;

  virtual bool isValid() const = 0;
  virtual std::vector<PhTensorSpec> inputSpecs() const = 0;
  virtual std::vector<PhTensorSpec> outputSpecs() const = 0;

  // Blocking inference. Returns an empty map on failure.
  virtual PhTensorMap run(const PhTensorMap &inputs) = 0;
};

// Abstract ML framework. Implemented by plugins (PhantomONNXRuntime,
// PhantomTorch, PhantomLightGBM) and registered with PhMlServer, mirroring
// PhAiProvider/PhAiServer. Core carries no vendor SDK dependency.
class PH_API PhMlBackend {
public:
  virtual ~PhMlBackend() = default;

  virtual std::string name() const = 0;
  virtual std::string displayName() const { return name(); }

  // Model file extensions this backend loads, e.g. {".onnx"}. Used by the
  // server to resolve a backend from a model path.
  virtual std::vector<std::string> supportedExtensions() const { return {}; }

  virtual bool supportsDevice(PhMlDevice device) const {
    return device == PhMlDevice::Auto || device == PhMlDevice::Cpu;
  }
  virtual bool supportsTraining() const { return false; }

  // Load a model into a resident session. Null on failure.
  virtual std::unique_ptr<PhMlSession>
  createSession(const PhModelDesc &desc) = 0;

  // Create a trainer. Null unless supportsTraining(). The trained model is
  // saved to a file that createSession() can then load.
  virtual std::unique_ptr<PhMlTrainer> createTrainer() { return nullptr; }
};
