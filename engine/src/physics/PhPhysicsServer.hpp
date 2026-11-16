#pragma once

#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "physics/PhPhysics2d.hpp"
#include "physics/PhPhysicsProvider.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

// A registered backend, as a caller choosing one sees it.
struct PH_API PhPhysicsProviderInfo {
  std::string name;
  std::vector<std::string> features;
  bool isDefault = false;
};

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

  // Every backend with the features it supports, in registration order.
  std::vector<PhPhysicsProviderInfo> getProviders() const;

  // --- 2D -------------------------------------------------------------------

  void register2dProvider(const std::shared_ptr<PhPhysics2dProvider> &provider);
  // ⚠️ Destroys every world the provider made before it returns: they are its
  // module's code. A world handed out (create2dWorld) then does nothing.
  void unregister2dProvider(const std::string &name);
  std::vector<std::string> get2dProviderNames() const;
  // The named backend's, the first registered when the name is empty or
  // unknown; null when there is none.
  std::unique_ptr<PhPhysics2dWorld>
  create2dWorld(const std::string &provider, const PhPhysics2dWorldDesc &desc,
                std::string *made = nullptr);
};
