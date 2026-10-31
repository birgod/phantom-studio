#include "PhKinematicsServer.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <mutex>

namespace {
constexpr const char *kBuiltin = "dls";
}

struct PhKinematicsServer::Impl {
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhKinematicsProvider>> providers;

  std::shared_ptr<PhKinematicsProvider> find(const std::string &name) const {
    for (const auto &provider : providers)
      if (provider->name() == name)
        return provider;
    return nullptr;
  }
};

PhKinematicsServer::PhKinematicsServer() : _impl(std::make_unique<Impl>()) {}

PhKinematicsServer::~PhKinematicsServer() = default;

bool PhKinematicsServer::initialize() {
  // First, so it leads the list; plugins initialize earlier and may already
  // have registered theirs.
  std::lock_guard lock(_impl->mutex);
  if (!_impl->find(kBuiltin))
    _impl->providers.insert(_impl->providers.begin(),
                            phCreateDlsKinematicsProvider());
  return true;
}

void PhKinematicsServer::finalize() {
  std::lock_guard lock(_impl->mutex);
  _impl->providers.clear();
}

void PhKinematicsServer::registerProvider(
    std::shared_ptr<PhKinematicsProvider> provider) {
  if (!provider || provider->name().empty())
    return;
  std::lock_guard lock(_impl->mutex);
  const std::string name = provider->name();
  auto &list = _impl->providers;
  const auto it = std::ranges::find_if(
      list, [&](const auto &entry) { return entry->name() == name; });
  if (it != list.end())
    *it = std::move(provider);
  else
    list.push_back(std::move(provider));
}

void PhKinematicsServer::unregisterProvider(const std::string &name) {
  std::lock_guard lock(_impl->mutex);
  std::erase_if(_impl->providers,
                [&](const auto &entry) { return entry->name() == name; });
}

std::shared_ptr<PhKinematicsProvider>
PhKinematicsServer::getProvider(const std::string &name) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->find(name);
}

std::vector<std::string> PhKinematicsServer::getProviderNames() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> names;
  for (const auto &provider : _impl->providers)
    names.push_back(provider->name());
  return names;
}

std::unique_ptr<PhKinematicsSolver>
PhKinematicsServer::createSolver(const PhKinematicModel &model,
                                 const std::string &provider) const {
  const auto chosen = getProvider(provider.empty() ? kBuiltin : provider);
  return chosen ? chosen->createSolver(model) : nullptr;
}

PH_REGISTRATION {
  PhType<PhKinematicsServer>("KinematicsServer")
      .module("Kinematics")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getProviderNames", &PhKinematicsServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "The ways of solving inverse kinematics there are: the engine's "
            "own (\"dls\") and those plugins add.")
      .method("unregisterProvider", &PhKinematicsServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true);
}
