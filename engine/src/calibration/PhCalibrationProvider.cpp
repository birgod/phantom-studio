#include "calibration/PhCalibrationProvider.hpp"

#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "core/PhProviderServer.hpp"

#include <algorithm>
#include <cmath>
#include <random>

namespace {

constexpr const char *kNoProvider =
    "Nothing here can solve a calibration: enable the OpenCV plugin.";

// The provider asked: the default, or the first registered. Leased through
// the question, so its plugin going meanwhile waits for it.
PhProviderServer::Lease<PhCalibrationProvider> solver() {
  auto *providers = PhEngine::getInstance().findSubsystem<PhProviderServer>();
  return providers ? providers->lease<PhCalibrationProvider>()
                   : PhProviderServer::Lease<PhCalibrationProvider>{};
}

} // namespace

bool phCalibrationAvailable() { return static_cast<bool>(solver()); }

std::shared_ptr<PhImage> phDrawBoard(const PhCalibrationBoard &board,
                                     int pixelsPerCell) {
  const auto provider = solver();
  if (!provider || !board.isValid())
    return nullptr;
  return provider->drawBoard(board, pixelsPerCell);
}

PhBoardDetection phDetectBoard(const PhImage &image,
                               const PhCalibrationBoard &board) {
  const auto provider = solver();
  if (!provider || !board.isValid())
    return {};
  return provider->detectBoard(image, board);
}

PhIntrinsicsSolution
phSolveIntrinsics(const std::vector<PhCalibrationView> &views, int width,
                  int height, const PhIntrinsicsOptions &options) {
  const auto provider = solver();
  if (!provider) {
    PhIntrinsicsSolution solution;
    solution.error = kNoProvider;
    return solution;
  }
  return provider->solveIntrinsics(views, width, height, options);
}

PhPoseSolution phSolvePose(const PhCameraIntrinsics &intrinsics,
                           const PhCalibrationView &view) {
  const auto provider = solver();
  if (!provider) {
    PhPoseSolution solution;
    solution.error = kNoProvider;
    return solution;
  }
  return provider->solvePose(intrinsics, view);
}

std::vector<PhPictureMatches>
phMatchPictures(const std::vector<std::shared_ptr<const PhImage>> &pictures) {
  const auto provider = solver();
  return provider ? provider->matchPictures(pictures)
                  : std::vector<PhPictureMatches>{};
}

PhPoseSolution phSolvePoseAllowingStrays(const PhCameraIntrinsics &intrinsics,
                                         const PhCalibrationView &view,
                                         float tolerance, int attempts) {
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
    const PhPoseSolution tried = phSolvePose(intrinsics, some);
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
    solution = phSolvePose(intrinsics, agreed);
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
