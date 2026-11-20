#pragma once

#include "core/PhProvider.hpp"
#include "ml/PhMlTrainer.hpp"
#include "ml/PhMlTypes.hpp"
#include "reflection/PhApi.hpp"

#include <map>
#include <memory>
#include <string>
#include <string_view>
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

  // What the model file says of itself beyond its tensors: an ONNX model's
  // custom metadata (an Ultralytics export's "names", a training tool's
  // "classes"). Empty when it says nothing or the backend cannot tell.
  virtual std::map<std::string, std::string> metadata() const { return {}; }
};

// Abstract ML framework. Implemented by plugins (PhantomONNXRuntime,
// PhantomTorch, PhantomLightGBM) and registered with PhProviderServer,
// mirroring PhAiProvider/PhAiServer. Core carries no vendor SDK dependency.
class PH_API PhMlBackend : public PhProvider {
public:
  static constexpr std::string_view kKind = "ml";
  virtual ~PhMlBackend() = default;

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

// The ML backends are the provider server's (PhProviderServer, kind "ml").
// The engine's own passthrough loads nothing and echoes each input, so the
// tensor plumbing runs without a plugin.
PH_API std::shared_ptr<PhMlBackend> phCreateBuiltinMlBackend();
PH_API std::shared_ptr<PhMlBackend> phMlBackend(const std::string &name);
PH_API std::vector<std::string> phMlBackendNames();
// The first backend whose supportedExtensions() has the path's.
PH_API std::shared_ptr<PhMlBackend> phMlBackendForPath(const std::string &path);
// The default (PhProviderServer::setDefault), else the first registered.
PH_API std::shared_ptr<PhMlBackend> phDefaultMlBackend();
// The backend desc names, else the one for its file, else the default, and a
// session of it. Null on failure; a named backend that is not there is one.
PH_API std::unique_ptr<PhMlSession> phCreateMlSession(const PhModelDesc &desc);
