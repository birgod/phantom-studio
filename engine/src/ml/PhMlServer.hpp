#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// Registry of ML backends. Plugins (PhantomONNXRuntime, PhantomTorch,
// PhantomLightGBM) register their frameworks here, mirroring PhAiServer. Graph
// nodes and model resources resolve a backend by name / file extension and
// create resident sessions. Headless-capable. A builtin passthrough backend is
// registered by default so the tensor/session plumbing works without a plugin.
class PH_API PhMlServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMlServer();
  ~PhMlServer() override;

  PhMlServer(const PhMlServer &) = delete;
  PhMlServer &operator=(const PhMlServer &) = delete;
  PhMlServer(PhMlServer &&) = delete;
  PhMlServer &operator=(PhMlServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerBackend(const std::shared_ptr<PhMlBackend> &backend);
  void unregisterBackend(const std::string &name);
  bool hasBackend(const std::string &name) const;
  PhMlBackend *getBackend(const std::string &name) const;
  std::vector<std::string> getBackendNames() const;

  // Resolve a backend for a model path by matching supportedExtensions().
  PhMlBackend *findBackendForPath(const std::string &path) const;

  // First registered backend is the default; override explicitly.
  void setDefaultBackend(const std::string &name);
  PhMlBackend *getDefaultBackend() const;

  // Resolve the backend (desc.backend -> extension -> default) and create a
  // session. Null on failure.
  std::unique_ptr<PhMlSession> createSession(const PhModelDesc &desc) const;
};
