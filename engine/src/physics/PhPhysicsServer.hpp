#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include "PhPhysicsProvider.hpp"
#include "PhSubsystem.hpp"
#include <memory>
#include <string>
#include <vector>

class PH_API PhPhysicsServer : public PhSubsystem, public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPhysicsServer();
  ~PhPhysicsServer() override;

  PhPhysicsServer(const PhPhysicsServer &) = delete;
  PhPhysicsServer &operator=(const PhPhysicsServer &) = delete;
  PhPhysicsServer(PhPhysicsServer &&) = delete;
  PhPhysicsServer &operator=(PhPhysicsServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  void registerProvider(const std::shared_ptr<PhPhysicsProvider> &provider);
  void unregisterProvider(const std::string &name);
  bool hasProvider(const std::string &name) const;
  PhPhysicsProvider *getProvider(const std::string &name) const;
  std::vector<std::string> getProviderNames() const;

  void setDefaultProvider(const std::string &name);
  PhPhysicsProvider *getDefaultProvider() const;
};
