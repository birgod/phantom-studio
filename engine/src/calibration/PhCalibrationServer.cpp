#include "calibration/PhCalibrationServer.hpp"

#include "core/PhImage.hpp"
#include "core/PhProvided.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <cmath>
#include <random>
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
  PhProvided::note("calibration", name);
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
                               int pixelsPerCell) const {
  std::shared_lock lock(_impl->mutex);
  if (_impl->providers.empty() || !board.isValid())
    return nullptr;
  return _impl->providers.front()->drawBoard(board, pixelsPerCell);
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

std::vector<PhPictureMatches> PhCalibrationServer::matchPictures(
    const std::vector<std::shared_ptr<const PhImage>> &pictures) const {
  std::shared_lock lock(_impl->mutex);
  if (_impl->providers.empty())
    return {};
  return _impl->providers.front()->matchPictures(pictures);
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

PhPoseSolution PhCalibrationServer::solvePoseAllowingStrays(
    const PhCameraIntrinsics &intrinsics, const PhCalibrationView &view,
    float tolerance, int attempts) const {
  constexpr size_t kSubset = 8;
  PhPoseSolution solution;
  const size_t count = view.objectPoints.size();
  if (count < kSubset || count != view.imagePoints.size()) {
    solution.error = "a pose needs at least 8 points";
    return solution;
  }
  const auto within = [&](const PhMatrix4f &pose) {
    std::vector<uint8_t> agreeing(count, 0);
    size_t total = 0;
    for (size_t i = 0; i < count; ++i) {
      const PhVector3f &p = view.objectPoints[i];
      const PhVector4f seen(pose * PhVector4f(p.x(), p.y(), p.z(), 1.0f));
      if (seen.z() <= 0.0f)
        continue;
      const PhVector2f pixel =
          intrinsics.project(PhVector3f(seen.x(), seen.y(), seen.z()));
      if (std::hypot(pixel.x() - view.imagePoints[i].x(),
                     pixel.y() - view.imagePoints[i].y()) <= tolerance) {
        agreeing[i] = 1;
        ++total;
      }
    }
    return std::make_pair(total, agreeing);
  };

  // A fixed seed: the same points give the same answer, every time.
  std::mt19937 random(0x5eed);
  std::uniform_int_distribution<size_t> pick(0, count - 1);
  std::vector<uint8_t> best;
  size_t bestTotal = 0;
  for (int attempt = 0; attempt < attempts; ++attempt) {
    PhCalibrationView some;
    for (size_t i = 0; i < kSubset; ++i) {
      const size_t at = pick(random);
      some.objectPoints.push_back(view.objectPoints[at]);
      some.imagePoints.push_back(view.imagePoints[at]);
    }
    const PhPoseSolution tried = solvePose(intrinsics, some);
    if (!tried.solved)
      continue;
    auto [total, agreeing] = within(tried.opticalFromObject);
    if (total > bestTotal) {
      bestTotal = total;
      best = std::move(agreeing);
      // Nearly all of them: nothing better is going to turn up.
      if (bestTotal * 100 >= count * 95)
        break;
    }
  }
  if (bestTotal < kSubset) {
    solution.error = "no pose fits enough of the points";
    return solution;
  }
  // From all that agree, twice: more of them agree with the better pose.
  for (int round = 0; round < 2; ++round) {
    PhCalibrationView agreed;
    for (size_t i = 0; i < count; ++i)
      if (best[i]) {
        agreed.objectPoints.push_back(view.objectPoints[i]);
        agreed.imagePoints.push_back(view.imagePoints[i]);
      }
    solution = solvePose(intrinsics, agreed);
    if (!solution.solved)
      return solution;
    auto [total, agreeing] = within(solution.opticalFromObject);
    solution.inliers = agreed.objectPoints.size();
    if (total <= bestTotal)
      break;
    bestTotal = total;
    best = std::move(agreeing);
  }
  return solution;
}
