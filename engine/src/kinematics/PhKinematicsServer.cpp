#include "kinematics/PhKinematicsServer.hpp"

#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <mutex>

namespace {

constexpr const char *kBuiltin = "dls";

// A provider's solver as the server hands it out. The solver is the
// provider's code -- a plugin's, unmapped when it goes -- and whoever asked
// for it may hold it for as long as they like (an IK component keeps its own),
// so the server keeps the solver itself and destroys it when the provider is
// unregistered. What is handed out then answers with where it was asked to
// start, unreached.
struct HeldSolver {
  std::mutex mutex;
  std::unique_ptr<PhKinematicsSolver> solver;
  std::string provider;
  int coordinates = 0;
};

class PhServedSolver final : public PhKinematicsSolver {
public:
  explicit PhServedSolver(std::shared_ptr<HeldSolver> held)
      : _held(std::move(held)) {}

  PhIkResult solve(const PhIkRequest &request) override {
    std::lock_guard lock(_held->mutex);
    if (_held->solver)
      return _held->solver->solve(request);
    PhIkResult gone;
    gone.coordinates = request.seed;
    gone.coordinates.resize(static_cast<size_t>(_held->coordinates), 0.0);
    return gone;
  }

private:
  std::shared_ptr<HeldSolver> _held;
};

} // namespace

struct PhKinematicsServer::Impl {
  mutable std::mutex mutex;
  std::vector<std::shared_ptr<PhKinematicsProvider>> providers;
  std::vector<std::weak_ptr<HeldSolver>> served;

  std::shared_ptr<PhKinematicsProvider> find(const std::string &name) const {
    for (const auto &provider : providers)
      if (provider->name() == name)
        return provider;
    return nullptr;
  }

  // Every solver of the provider of this name destroyed (a solve under way
  // first finishes). Called with `mutex` held.
  void dropSolvers(const std::string &name) {
    std::erase_if(served, [](const auto &weak) { return weak.expired(); });
    for (const auto &weak : served)
      if (auto held = weak.lock(); held && held->provider == name) {
        std::lock_guard lock(held->mutex);
        held->solver.reset();
      }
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
  for (const auto &provider : _impl->providers)
    _impl->dropSolvers(provider->name());
  _impl->providers.clear();
}

void PhKinematicsServer::registerProvider(
    std::shared_ptr<PhKinematicsProvider> provider) {
  if (!provider || provider->name().empty())
    return;
  std::lock_guard lock(_impl->mutex);
  const std::string name = provider->name();
  PhProvided::note("kinematics", name);
  auto &list = _impl->providers;
  const auto it = std::ranges::find_if(
      list, [&](const auto &entry) { return entry->name() == name; });
  if (it != list.end()) {
    _impl->dropSolvers(name);
    *it = std::move(provider);
  } else
    list.push_back(std::move(provider));
}

void PhKinematicsServer::unregisterProvider(const std::string &name) {
  std::lock_guard lock(_impl->mutex);
  _impl->dropSolvers(name);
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
  if (!chosen)
    return nullptr;
  auto solver = chosen->createSolver(model);
  if (!solver)
    return nullptr;
  auto held = std::make_shared<HeldSolver>();
  held->solver = std::move(solver);
  held->provider = chosen->name();
  held->coordinates = model.coordinateCount();
  std::lock_guard lock(_impl->mutex);
  std::erase_if(_impl->served, [](const auto &weak) { return weak.expired(); });
  _impl->served.push_back(held);
  return std::make_unique<PhServedSolver>(std::move(held));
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
