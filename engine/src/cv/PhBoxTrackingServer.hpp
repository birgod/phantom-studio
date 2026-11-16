#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "cv/PhBoxTrackingProvider.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

// The ways of following a box there are (PhBoxTrackingProvider.hpp). The
// engine has none of its own: a plugin brings them (PhantomOpenCV). Safe from
// any thread.
class PH_API PhBoxTrackingServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBoxTrackingServer();
  ~PhBoxTrackingServer() override;

  PhBoxTrackingServer(const PhBoxTrackingServer &) = delete;
  PhBoxTrackingServer &operator=(const PhBoxTrackingServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Replaces a provider of the same name.
  void registerProvider(std::shared_ptr<PhBoxTrackingProvider> provider);
  void unregisterProvider(const std::string &name);
  std::vector<std::string> getProviderNames() const;

  std::vector<PhBoxMethod> getMethods() const;
  std::optional<PhBoxMethod> findMethod(const std::string &name) const;
  std::vector<std::string> getMethodNames() const;
  // The first way that needs no model; empty when there is none.
  std::string defaultMethod() const;

  // A step of the way of this name, held as long as the caller likes (when
  // its plugin unloads, it answers that it is gone). Null with the reason
  // when there is no such way, it is given too few models, or it cannot be
  // made.
  std::unique_ptr<PhBoxTrackerStep>
  createStep(const std::string &method,
             const std::vector<std::string> &modelFiles,
             std::string &error) const;
};
