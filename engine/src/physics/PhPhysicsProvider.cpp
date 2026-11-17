#include "physics/PhPhysicsProvider.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"
#include "reflection/PhReflection.hpp"

namespace {

using HeldWorld2d = PhProviderServer::HeldOf<PhPhysics2dWorld>;

// A world a backend made, as it is handed out: the world itself is kept by the
// provider server and destroyed when its backend goes (its plugin unloading).
// Gone, it does nothing.
class PhPhysics2dWorldProxy final : public PhPhysics2dWorld {
public:
  explicit PhPhysics2dWorldProxy(std::shared_ptr<HeldWorld2d> held)
      : _held(std::move(held)) {}
  ~PhPhysics2dWorldProxy() override {
    std::lock_guard lock(_held->mutex);
    _held->made.reset();
  }

  void rebuild(const PhPhysics2dSnapshot &snapshot) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      _held->made->rebuild(snapshot);
  }
  void moveKinematic(const std::string &body, const PhVector2f &target,
                     float targetAngle, double dt) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      _held->made->moveKinematic(body, target, targetAngle, dt);
  }
  void push(const PhPhysics2dPush &push) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      _held->made->push(push);
  }
  void step(double dt) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      _held->made->step(dt);
  }
  void writeBack(std::vector<PhPhysics2dBodyState> &out) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      _held->made->writeBack(out);
  }
  std::vector<PhPhysics2dContact> drainContacts() override {
    std::lock_guard lock(_held->mutex);
    return _held->made ? _held->made->drainContacts()
                       : std::vector<PhPhysics2dContact>{};
  }
  PhPhysics2dRayHit raycast(const PhVector2f &origin,
                            const PhVector2f &translation,
                            uint32_t mask) override {
    std::lock_guard lock(_held->mutex);
    return _held->made ? _held->made->raycast(origin, translation, mask)
                       : PhPhysics2dRayHit{};
  }

private:
  std::shared_ptr<HeldWorld2d> _held;
};

PhProviderServer *providers() {
  return PhEngine::getInstance().findSubsystem<PhProviderServer>();
}

} // namespace

std::shared_ptr<PhPhysicsProvider> phPhysicsProvider(const std::string &name) {
  auto *server = providers();
  return server ? server->choose<PhPhysicsProvider>(name) : nullptr;
}

std::vector<PhPhysicsProviderInfo> phPhysicsProviders() {
  std::vector<PhPhysicsProviderInfo> found;
  auto *server = providers();
  if (!server)
    return found;
  const std::string chosen =
      server->getDefaultName(std::string(PhPhysicsProvider::kKind));
  for (const auto &provider : server->leaseAll<PhPhysicsProvider>()) {
    PhPhysicsProviderInfo info{.name = provider->name(),
                               .isDefault = provider->name() == chosen};
    // Every flag the backend declares, so a feature added to the enum is
    // reported the day a backend claims it.
    const uint32_t features = provider->capabilities().features;
    for (uint32_t bit = 0; bit < 32; ++bit)
      if (features & (1u << bit))
        info.features.push_back(
            phPhysicsFeatureName(static_cast<PhPhysicsFeature>(1u << bit)));
    found.push_back(std::move(info));
  }
  return found;
}

std::unique_ptr<PhPhysics2dWorld>
phCreate2dWorld(const std::string &name, const PhPhysics2dWorldDesc &desc,
                std::string *made) {
  auto *server = providers();
  if (!server)
    return nullptr;
  auto provider = server->lease<PhPhysics2dProvider>(name);
  if (!provider)
    provider = server->lease<PhPhysics2dProvider>();
  if (!provider)
    return nullptr;
  auto world = provider->createWorld(desc);
  if (!world)
    return nullptr;
  if (made)
    *made = provider->name();
  return std::make_unique<PhPhysics2dWorldProxy>(server->hold(
      PhPhysics2dProvider::kKind, provider->name(), {}, std::move(world)));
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

  PhModule("Physics")
      .function("providers", &phPhysicsProviders)
      .meta(PhMeta::Description,
            "Every 3D physics backend and what it can simulate. Check before "
            "choosing one for a scene: a model built on joints or tendons only "
            "behaves correctly on a backend that supports them. The 2D ones: "
            "ProviderServer.getNames(\"physics2d\"); the default either way: "
            "ProviderServer.setDefault.");
}
