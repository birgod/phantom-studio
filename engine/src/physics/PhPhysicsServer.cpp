#include "physics/PhPhysicsServer.hpp"

#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace {

// A world a backend made, held by the server and the one it was handed to: the
// server lets go of the backend's world before the backend's module goes.
struct HeldWorld2d {
  std::mutex mutex;
  std::string provider;
  std::unique_ptr<PhPhysics2dWorld> world;
};

class PhPhysics2dWorldProxy final : public PhPhysics2dWorld {
public:
  explicit PhPhysics2dWorldProxy(std::shared_ptr<HeldWorld2d> held)
      : _held(std::move(held)) {}
  ~PhPhysics2dWorldProxy() override {
    std::lock_guard lock(_held->mutex);
    _held->world.reset();
  }
  void rebuild(const PhPhysics2dSnapshot &snapshot) override {
    std::lock_guard lock(_held->mutex);
    if (_held->world)
      _held->world->rebuild(snapshot);
  }
  void moveKinematic(const std::string &body, const PhVector2f &target,
                     float targetAngle, double dt) override {
    std::lock_guard lock(_held->mutex);
    if (_held->world)
      _held->world->moveKinematic(body, target, targetAngle, dt);
  }
  void push(const PhPhysics2dPush &push) override {
    std::lock_guard lock(_held->mutex);
    if (_held->world)
      _held->world->push(push);
  }
  void step(double dt) override {
    std::lock_guard lock(_held->mutex);
    if (_held->world)
      _held->world->step(dt);
  }
  void writeBack(std::vector<PhPhysics2dBodyState> &out) override {
    std::lock_guard lock(_held->mutex);
    if (_held->world)
      _held->world->writeBack(out);
  }
  std::vector<PhPhysics2dContact> drainContacts() override {
    std::lock_guard lock(_held->mutex);
    return _held->world ? _held->world->drainContacts()
                        : std::vector<PhPhysics2dContact>{};
  }
  PhPhysics2dRayHit raycast(const PhVector2f &origin,
                            const PhVector2f &translation,
                            uint32_t mask) override {
    std::lock_guard lock(_held->mutex);
    return _held->world ? _held->world->raycast(origin, translation, mask)
                        : PhPhysics2dRayHit{};
  }

private:
  std::shared_ptr<HeldWorld2d> _held;
};

} // namespace

struct PhPhysicsServer::Impl {
  std::mutex mutex2d;
  std::vector<std::shared_ptr<PhPhysics2dProvider>> providers2d;
  std::vector<std::weak_ptr<HeldWorld2d>> worlds2d;

  std::unordered_map<std::string, std::shared_ptr<PhPhysicsProvider>> providers;
  std::vector<std::string> providerOrder;
  std::string defaultProvider;
  bool initialized = false;
};

PhPhysicsServer::PhPhysicsServer() : _impl(std::make_unique<Impl>()) {}

PhPhysicsServer::~PhPhysicsServer() = default;

bool PhPhysicsServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  PhProvided::setDefault("physics", [this] { return _impl->defaultProvider; });
  PhProvided::setDefault("physics2d", [this] {
    std::lock_guard lock(_impl->mutex2d);
    return _impl->providers2d.empty() ? std::string()
                                      : _impl->providers2d.front()->name();
  });
  return true;
}

void PhPhysicsServer::finalize() {
  if (!_impl->initialized)
    return;
  for (const auto &name : get2dProviderNames())
    unregister2dProvider(name);
  _impl->providers.clear();
  _impl->providerOrder.clear();
  _impl->defaultProvider.clear();
  PhProvided::setDefault("physics", {});
  PhProvided::setDefault("physics2d", {});
  _impl->initialized = false;
}

void PhPhysicsServer::registerProvider(
    const std::shared_ptr<PhPhysicsProvider> &provider) {
  if (!provider)
    return;
  const std::string name = provider->name();
  if (name.empty() || _impl->providers.contains(name))
    return;
  _impl->providers[name] = provider;
  _impl->providerOrder.push_back(name);
  PhProvided::note("physics", name);
  if (_impl->defaultProvider.empty())
    _impl->defaultProvider = name;
}

void PhPhysicsServer::unregisterProvider(const std::string &name) {
  _impl->providers.erase(name);
  std::erase(_impl->providerOrder, name);
  if (_impl->defaultProvider == name)
    _impl->defaultProvider =
        _impl->providerOrder.empty() ? std::string() : _impl->providerOrder[0];
}

bool PhPhysicsServer::hasProvider(const std::string &name) const {
  return _impl->providers.contains(name);
}

PhPhysicsProvider *PhPhysicsServer::getProvider(const std::string &name) const {
  auto it = _impl->providers.find(name);
  return it == _impl->providers.end() ? nullptr : it->second.get();
}

std::vector<std::string> PhPhysicsServer::getProviderNames() const {
  std::vector<std::string> names;
  names.reserve(_impl->providers.size());
  for (const auto &name : _impl->providerOrder)
    if (_impl->providers.contains(name))
      names.push_back(name);
  return names;
}

void PhPhysicsServer::setDefaultProvider(const std::string &name) {
  if (_impl->providers.contains(name))
    _impl->defaultProvider = name;
}

PhPhysicsProvider *PhPhysicsServer::getDefaultProvider() const {
  return getProvider(_impl->defaultProvider);
}

std::vector<PhPhysicsProviderInfo> PhPhysicsServer::getProviders() const {
  std::vector<PhPhysicsProviderInfo> providers;
  for (const auto &name : getProviderNames()) {
    const PhPhysicsProvider *provider = getProvider(name);
    if (!provider)
      continue;
    PhPhysicsProviderInfo info{.name = name,
                               .isDefault = name == _impl->defaultProvider};
    // Every flag the backend declares, so a feature added to the enum is
    // reported the day a backend claims it.
    const uint32_t features = provider->capabilities().features;
    for (uint32_t bit = 0; bit < 32; ++bit)
      if (features & (1u << bit))
        info.features.push_back(
            phPhysicsFeatureName(static_cast<PhPhysicsFeature>(1u << bit)));
    providers.push_back(std::move(info));
  }
  return providers;
}

void PhPhysicsServer::register2dProvider(
    const std::shared_ptr<PhPhysics2dProvider> &provider) {
  if (!provider || provider->name().empty())
    return;
  std::lock_guard lock(_impl->mutex2d);
  for (const auto &existing : _impl->providers2d)
    if (existing->name() == provider->name())
      return;
  _impl->providers2d.push_back(provider);
  PhProvided::note("physics2d", provider->name());
}

void PhPhysicsServer::unregister2dProvider(const std::string &name) {
  std::vector<std::shared_ptr<HeldWorld2d>> made;
  {
    std::lock_guard lock(_impl->mutex2d);
    std::erase_if(_impl->providers2d,
                  [&](const auto &p) { return p->name() == name; });
    std::erase_if(_impl->worlds2d, [&](const auto &weak) {
      auto held = weak.lock();
      if (!held)
        return true;
      if (held->provider != name)
        return false;
      made.push_back(std::move(held));
      return true;
    });
  }
  // Each waits for its world's call in progress, if any.
  for (const auto &held : made) {
    std::lock_guard lock(held->mutex);
    held->world.reset();
  }
}

std::vector<std::string> PhPhysicsServer::get2dProviderNames() const {
  std::lock_guard lock(_impl->mutex2d);
  std::vector<std::string> names;
  for (const auto &provider : _impl->providers2d)
    names.push_back(provider->name());
  return names;
}

std::unique_ptr<PhPhysics2dWorld>
PhPhysicsServer::create2dWorld(const std::string &name,
                               const PhPhysics2dWorldDesc &desc,
                               std::string *made) {
  std::shared_ptr<PhPhysics2dProvider> provider;
  {
    std::lock_guard lock(_impl->mutex2d);
    for (const auto &p : _impl->providers2d)
      if (p->name() == name)
        provider = p;
    if (!provider && !_impl->providers2d.empty())
      provider = _impl->providers2d.front();
  }
  if (!provider)
    return nullptr;
  auto world = provider->createWorld(desc);
  if (!world)
    return nullptr;
  auto held = std::make_shared<HeldWorld2d>();
  held->provider = provider->name();
  held->world = std::move(world);
  {
    std::lock_guard lock(_impl->mutex2d);
    _impl->worlds2d.push_back(held);
  }
  if (made)
    *made = held->provider;
  return std::make_unique<PhPhysics2dWorldProxy>(std::move(held));
}

PH_REGISTRATION {
  PhType<PhPhysics2dRayHit>("RayHit2d")
      .module("Physics")
      .constructor<>()
      .property("hit", &PhPhysics2dRayHit::hit)
      .property("body", &PhPhysics2dRayHit::body)
      .meta(PhMeta::Description, "The id of the node whose body it hit")
      .property("shape", &PhPhysics2dRayHit::shape)
      .meta(PhMeta::Description, "The id of the collider it hit")
      .property("point", &PhPhysics2dRayHit::point)
      .property("normal", &PhPhysics2dRayHit::normal)
      .property("fraction", &PhPhysics2dRayHit::fraction)
      .meta(PhMeta::Description, "How far along the ray, 0..1");

  PhType<PhPhysicsProviderInfo>("PhysicsProviderInfo")
      .module("Physics")
      .constructor<>()
      .property("name", &PhPhysicsProviderInfo::name)
      .property("features", &PhPhysicsProviderInfo::features)
      .property("isDefault", &PhPhysicsProviderInfo::isDefault);

  PhType<PhPhysicsServer>("PhysicsServer")
      .module("Physics")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhPhysicsServer::initialize)
      .method("finalize", &PhPhysicsServer::finalize)
      .method("hasProvider", &PhPhysicsServer::hasProvider)
      .meta(PhMeta::ReadOnly, true)
      .method("getProviderNames", &PhPhysicsServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .method("getProviders", &PhPhysicsServer::getProviders)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "Every physics backend and what it can simulate. Check before "
            "choosing one for a scene: a model built on joints or tendons "
            "only behaves correctly on a backend that supports them.")
      .method("setDefaultProvider", &PhPhysicsServer::setDefaultProvider)
      .method("get2dProviderNames", &PhPhysicsServer::get2dProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The backends a 2D scene's physics can run on; the first is used "
            "when its world names none")
      .method("unregister2dProvider", &PhPhysicsServer::unregister2dProvider)
      .meta(PhMeta::Internal, true);
}
