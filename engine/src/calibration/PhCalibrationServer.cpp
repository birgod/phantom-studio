#include "PhCalibrationServer.hpp"
#include "PhImage.hpp"
#include "PhReflection.hpp"
#include <algorithm>
#include <shared_mutex>

namespace {

constexpr const char *kNoProvider =
    "Nothing here can solve a calibration: enable the OpenCV plugin.";

} // namespace

struct PhCalibrationServer::Impl {
  // Held shared through a question, so unregistering (a plugin going, with its
  // code) waits for the ones under way.
  mutable std::shared_mutex mutex;
  std::vector<std::shared_ptr<PhCalibrationProvider>> providers;
};

PhCalibrationServer::PhCalibrationServer() : _impl(std::make_unique<Impl>()) {}

PhCalibrationServer::~PhCalibrationServer() = default;

bool PhCalibrationServer::initialize() { return true; }

void PhCalibrationServer::finalize() {
  std::unique_lock lock(_impl->mutex);
  _impl->providers.clear();
}

void PhCalibrationServer::registerProvider(
    std::shared_ptr<PhCalibrationProvider> provider) {
  if (!provider)
    return;
  std::unique_lock lock(_impl->mutex);
  const std::string name = provider->name();
  for (auto &existing : _impl->providers)
    if (existing->name() == name) {
      existing = std::move(provider);
      return;
    }
  _impl->providers.push_back(std::move(provider));
}

void PhCalibrationServer::unregisterProvider(const std::string &name) {
  std::unique_lock lock(_impl->mutex);
  std::erase_if(_impl->providers,
                [&](const auto &provider) { return provider->name() == name; });
}

std::vector<std::string> PhCalibrationServer::getProviderNames() const {
  std::shared_lock lock(_impl->mutex);
  std::vector<std::string> names;
  for (const auto &provider : _impl->providers)
    names.push_back(provider->name());
  return names;
}

bool PhCalibrationServer::hasProvider() const {
  std::shared_lock lock(_impl->mutex);
  return !_impl->providers.empty();
}

std::shared_ptr<PhImage>
PhCalibrationServer::drawBoard(const PhCalibrationBoard &board,
                               int pixelsPerSquare) const {
  std::shared_lock lock(_impl->mutex);
  if (_impl->providers.empty() || !board.isValid())
    return nullptr;
  return _impl->providers.front()->drawBoard(board, pixelsPerSquare);
}

PhBoardDetection
PhCalibrationServer::detectBoard(const PhImage &image,
                                 const PhCalibrationBoard &board) const {
  std::shared_lock lock(_impl->mutex);
  if (_impl->providers.empty() || !board.isValid())
    return {};
  return _impl->providers.front()->detectBoard(image, board);
}

PhIntrinsicsSolution PhCalibrationServer::solveIntrinsics(
    const std::vector<PhCalibrationView> &views, int width, int height,
    const PhIntrinsicsOptions &options) const {
  std::shared_lock lock(_impl->mutex);
  if (_impl->providers.empty()) {
    PhIntrinsicsSolution solution;
    solution.error = kNoProvider;
    return solution;
  }
  return _impl->providers.front()->solveIntrinsics(views, width, height,
                                                   options);
}

PhPoseSolution
PhCalibrationServer::solvePose(const PhCameraIntrinsics &intrinsics,
                               const PhCalibrationView &view) const {
  std::shared_lock lock(_impl->mutex);
  if (_impl->providers.empty()) {
    PhPoseSolution solution;
    solution.error = kNoProvider;
    return solution;
  }
  return _impl->providers.front()->solvePose(intrinsics, view);
}

PH_REGISTRATION {
  PhType<PhCalibrationServer>("CalibrationServer")
      .module("Calibration")
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("getProviderNames", &PhCalibrationServer::getProviderNames)
      .meta(PhMeta::ReadOnly, true)
      .meta(PhMeta::Description,
            "What can solve a calibration here: none until a plugin brings one "
            "(PhantomOpenCV).")
      .method("unregisterProvider", &PhCalibrationServer::unregisterProvider)
      .params({"name"})
      .meta(PhMeta::Internal, true);
}
