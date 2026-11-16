#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "cv/PhFaceProvider.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The ways of finding faces there are (PhFaceProvider.hpp). The engine has none
// of its own: a plugin brings them (PhantomDlib, PhantomOpenCV). Safe from any
// thread.
class PH_API PhFaceServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhFaceServer();
  ~PhFaceServer() override;

  PhFaceServer(const PhFaceServer &) = delete;
  PhFaceServer &operator=(const PhFaceServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Replaces a provider of the same name.
  void registerProvider(std::shared_ptr<PhFaceProvider> provider);
  void unregisterProvider(const std::string &name);
  std::vector<std::string> getProviderNames() const;

  // Every way of a stage, in the order the providers were registered.
  std::vector<PhFaceMethod> getMethods(PhFaceStage stage) const;
  std::optional<PhFaceMethod> findMethod(const std::string &name) const;
  // The names of a stage's ways, for scripts and the MCP tools.
  std::vector<std::string> getMethodNames(PhFaceStage stage) const;

  // A step of the way of this name. Held as long as the caller likes: when its
  // provider is unregistered (its plugin unloading) the provider's step inside
  // is destroyed, and this answers that it is gone. Null with the reason when
  // there is no such way or it cannot be made.
  std::unique_ptr<PhFaceStep> createStep(const std::string &method,
                                         const std::string &modelFile,
                                         const PhFaceStepOptions &options,
                                         std::string &error) const;
};
