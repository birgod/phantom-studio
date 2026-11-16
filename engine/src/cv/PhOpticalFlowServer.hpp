#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "cv/PhOpticalFlowProvider.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The ways of finding optical flow there are (PhOpticalFlowProvider.hpp): the
// engine's own (a network, as an ONNX model) and a plugin's (PhantomOpenCV).
// Safe from any thread.
class PH_API PhOpticalFlowServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOpticalFlowServer();
  ~PhOpticalFlowServer() override;

  PhOpticalFlowServer(const PhOpticalFlowServer &) = delete;
  PhOpticalFlowServer &operator=(const PhOpticalFlowServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Replaces a provider of the same name.
  void registerProvider(std::shared_ptr<PhOpticalFlowProvider> provider);
  void unregisterProvider(const std::string &name);
  std::vector<std::string> getProviderNames() const;

  // Every way, in the order the providers were registered.
  std::vector<PhFlowMethod> getMethods() const;
  std::optional<PhFlowMethod> findMethod(const std::string &name) const;
  // The ways' names, for scripts and the MCP tools.
  std::vector<std::string> getMethodNames() const;
  // The first way of a kind that needs no model; empty when there is none.
  std::string defaultMethod(PhFlowKind kind) const;

  // A step of the way of this name. Held as long as the caller likes: when its
  // provider is unregistered (its plugin unloading) the step inside is
  // destroyed, and this answers that it is gone. Null with the reason when
  // there is no such way or it cannot be made.
  std::unique_ptr<PhDenseFlowStep> createDense(const std::string &method,
                                               const std::string &modelFile,
                                               const PhFlowStepOptions &options,
                                               std::string &error) const;
  // A dense way follows points too: each where its flow takes it.
  std::unique_ptr<PhPointFlowStep>
  createPoints(const std::string &method, const std::string &modelFile,
               const PhFlowStepOptions &options, std::string &error) const;
};
