#include "kinematics/PhKinematicsProvider.hpp"

#include "PhEngine.hpp"
#include "core/PhProviderServer.hpp"

namespace {

using HeldSolver = PhProviderServer::HeldOf<PhKinematicsSolver>;

// A provider's solver as it is handed out: the solver itself is kept by the
// provider server and destroyed when its provider goes. Gone, it answers with
// the seed, unreached.
class PhServedSolver final : public PhKinematicsSolver {
public:
  PhServedSolver(std::shared_ptr<HeldSolver> held, int coordinates)
      : _held(std::move(held)), _coordinates(coordinates) {}

  PhIkResult solve(const PhIkRequest &request) override {
    std::lock_guard lock(_held->mutex);
    if (_held->made)
      return _held->made->solve(request);
    PhIkResult gone;
    gone.coordinates = request.seed;
    gone.coordinates.resize(static_cast<size_t>(_coordinates), 0.0);
    return gone;
  }

private:
  std::shared_ptr<HeldSolver> _held;
  int _coordinates;
};

} // namespace

std::unique_ptr<PhKinematicsSolver>
phCreateKinematicsSolver(const PhKinematicModel &model,
                         const std::string &provider) {
  auto *providers = PhEngine::getInstance().findSubsystem<PhProviderServer>();
  // No engine (a tool, a test): the engine's own, which is the default.
  if (!providers)
    return phCreateDlsKinematicsProvider()->createSolver(model);
  const auto chosen = providers->lease<PhKinematicsProvider>(provider);
  if (!chosen)
    return nullptr;
  auto solver = chosen->createSolver(model);
  if (!solver)
    return nullptr;
  return std::make_unique<PhServedSolver>(
      providers->hold(PhKinematicsProvider::kKind, chosen->name(), {},
                      std::move(solver)),
      model.coordinateCount());
}
