#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "kinematics/PhKinematicsProvider.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// The ways of solving kinematics there are. The engine's own damped least
// squares solver ("dls") is always here, so a robot can be solved headless and
// without a plugin. Safe from any thread.
class PH_API PhKinematicsServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhKinematicsServer();
  ~PhKinematicsServer() override;

  PhKinematicsServer(const PhKinematicsServer &) = delete;
  PhKinematicsServer &operator=(const PhKinematicsServer &) = delete;

  bool initialize() override;
  void finalize() override;

  // Replaces a provider of the same name.
  void registerProvider(std::shared_ptr<PhKinematicsProvider> provider);
  void unregisterProvider(const std::string &name);
  std::shared_ptr<PhKinematicsProvider>
  getProvider(const std::string &name) const;
  // Registration order, the engine's own first.
  std::vector<std::string> getProviderNames() const;

  // A solver for `model` from the provider of this name, or from the engine's
  // own when the name is empty. Null when there is no such provider or it
  // cannot solve the model. Held as long as the caller likes: when its
  // provider is unregistered (its plugin unloading) the provider's solver
  // inside is destroyed, and this answers with the seed, unreached.
  std::unique_ptr<PhKinematicsSolver>
  createSolver(const PhKinematicModel &model,
               const std::string &provider = {}) const;
};

// The engine's own provider: damped least squares (Levenberg-Marquardt) over
// the stacked targets, within the joints' limits.
PH_API std::shared_ptr<PhKinematicsProvider> phCreateDlsKinematicsProvider();
