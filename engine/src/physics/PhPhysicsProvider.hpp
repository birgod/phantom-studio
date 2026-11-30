#pragma once

#include "core/PhProvider.hpp"
#include "physics/PhPhysics2d.hpp"
#include "physics/PhPhysicsTypes.hpp"
#include "physics/PhPhysicsWorld.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>
#include <vector>

class PH_API PhPhysicsProvider : public PhProvider {
public:
  static constexpr std::string_view kKind = "physics";
  virtual ~PhPhysicsProvider() = default;

  virtual PhPhysicsCapabilities capabilities() const = 0;
  virtual std::unique_ptr<PhPhysicsWorld>
  createWorld(const PhPhysicsWorldDesc &desc) = 0;
};

// A registered backend, as a caller choosing one sees it.
struct PH_API PhPhysicsProviderInfo {
  std::string name;
  std::vector<std::string> features;
  bool isDefault = false;
};

// The physics backends are the provider server's (PhProviderServer, kinds
// "physics" and "physics2d").
//
// The backend of this name, or the default when the name is empty; null when
// there is none.
PH_API std::shared_ptr<PhPhysicsProvider>
phPhysicsProvider(const std::string &name = {});
// Every backend with the features it supports, in registration order.
PH_API std::vector<PhPhysicsProviderInfo> phPhysicsProviders();
// A world of the named backend, the default when the name is empty or
// unknown; null when there is none. `made` says whose it is. For a world
// outside a scene's own (a character's springs): ⚠️ held, as a 2D one is --
// when the backend goes the world inside is destroyed first, and the one
// handed out then does nothing.
PH_API std::unique_ptr<PhPhysicsWorld>
phCreatePhysicsWorld(const std::string &name, const PhPhysicsWorldDesc &desc,
                     std::string *made = nullptr);
// A 2D world of the named backend, the default when the name is empty or
// unknown; null when there is none. `made` says whose it is. ⚠️ Held: when the
// backend goes (its plugin unloading) the world inside is destroyed first, and
// the one handed out then does nothing.
PH_API std::unique_ptr<PhPhysics2dWorld>
phCreate2dWorld(const std::string &name, const PhPhysics2dWorldDesc &desc,
                std::string *made = nullptr);
