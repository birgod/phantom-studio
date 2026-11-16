#include "calibration/PhCameraRig.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>
#include <random>

#include <Eigen/Dense>

namespace {

using Vec3 = Eigen::Vector3d;
using Mat3 = Eigen::Matrix3d;

constexpr double kRadians = std::numbers::pi / 180.0;
constexpr double kDegrees = 180.0 / std::numbers::pi;
// Rays closer than this to their middle say nothing of the turn about them.
constexpr double kNarrowestSpread = 1.5;
// Two rays closer than this are no sample of a rotation.
constexpr double kClosestSample = 2.0;

Mat3 skew(const Vec3 &v) {
  Mat3 m;
  m << 0.0, -v.z(), v.y(), v.z(), 0.0, -v.x(), -v.y(), v.x(), 0.0;
  return m;
}

// The rotation taking each of `from` onto its `to`.
Mat3 alignment(const Mat3 &correlation) {
  const Eigen::JacobiSVD<Mat3> svd(correlation,
                                   Eigen::ComputeFullU | Eigen::ComputeFullV);
  Mat3 flip = Mat3::Identity();
  flip(2, 2) = (svd.matrixV() * svd.matrixU().transpose()).determinant() < 0.0
                   ? -1.0
                   : 1.0;
  return svd.matrixV() * flip * svd.matrixU().transpose();
}

// One overlap: the rays of those that agree, and what they say.
struct Overlap {
  int a = 0;
  int b = 0;
  int pairs = 0;
  std::vector<Vec3> inA;
  std::vector<Vec3> inB;
  Mat3 aFromB = Mat3::Identity();
  bool used = false;
  // So each overlap counts the same, however much was found in it. Otherwise
  // what will not close around a ring ends up in those with the least detail,
  // and it is the whole picture that is seen, not the places found.
  double weight = 1.0;
};

Overlap agreementOf(const PhRigRayPairs &given, const PhRigOptions &options) {
  Overlap overlap;
  overlap.a = given.a;
  overlap.b = given.b;
  const size_t count = std::min(given.inA.size(), given.inB.size());
  overlap.pairs = static_cast<int>(count);
  std::vector<Vec3> a, b;
  a.reserve(count);
  b.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const Vec3 ra = given.inA[i].toEigen().cast<double>();
    const Vec3 rb = given.inB[i].toEigen().cast<double>();
    if (ra.norm() > 0.0 && rb.norm() > 0.0) {
      a.push_back(ra.normalized());
      b.push_back(rb.normalized());
    }
  }
  if (static_cast<int>(a.size()) < options.fewestPairs)
    return overlap;

  const double close = std::cos(options.tolerance * kRadians);
  const double apart = std::cos(kClosestSample * kRadians);
  const auto agreeing = [&](const Mat3 &aFromB) {
    int agreed = 0;
    for (size_t i = 0; i < a.size(); ++i)
      if (a[i].dot(aFromB * b[i]) >= close)
        ++agreed;
    return agreed;
  };

  std::mt19937 random(static_cast<uint32_t>(given.a * 1009 + given.b));
  std::uniform_int_distribution<size_t> pick(0, a.size() - 1);
  Mat3 best = Mat3::Identity();
  int bestAgreed = -1;
  for (int attempt = 0; attempt < options.attempts; ++attempt) {
    const size_t i = pick(random);
    const size_t j = pick(random);
    if (a[i].dot(a[j]) > apart || b[i].dot(b[j]) > apart)
      continue;
    const Mat3 tried =
        alignment(b[i] * a[i].transpose() + b[j] * a[j].transpose());
    const int agreed = agreeing(tried);
    if (agreed > bestAgreed) {
      bestAgreed = agreed;
      best = tried;
    }
  }
  if (bestAgreed < options.fewestPairs)
    return overlap;

  // Fitted to all that agree, which lets a few more in, a few times over.
  std::vector<size_t> kept;
  for (int round = 0; round < 3; ++round) {
    kept.clear();
    Mat3 correlation = Mat3::Zero();
    for (size_t i = 0; i < a.size(); ++i)
      if (a[i].dot(best * b[i]) >= close) {
        kept.push_back(i);
        correlation += b[i] * a[i].transpose();
      }
    if (static_cast<int>(kept.size()) < options.fewestPairs)
      return overlap;
    best = alignment(correlation);
  }

  Vec3 middle = Vec3::Zero();
  for (const size_t i : kept)
    middle += a[i];
  middle.normalize();
  double spread = 0.0;
  for (const size_t i : kept)
    spread =
        std::max(spread, std::acos(std::clamp(a[i].dot(middle), -1.0, 1.0)));
  if (spread * kDegrees < kNarrowestSpread)
    return overlap;

  overlap.aFromB = best;
  for (const size_t i : kept) {
    overlap.inA.push_back(a[i]);
    overlap.inB.push_back(b[i]);
  }
  overlap.used = true;
  return overlap;
}

// Out from the first camera along the heaviest overlaps. False with a camera
// out of reach, which is named.
bool spanningRotations(int cameraCount, const std::vector<Overlap> &overlaps,
                       const std::vector<double> &weights,
                       std::vector<Mat3> &rotations, int &unreached) {
  rotations.assign(cameraCount, Mat3::Identity());
  std::vector<char> reached(cameraCount, 0);
  reached[0] = 1;
  for (int count = 1; count < cameraCount; ++count) {
    int next = -1;
    for (size_t i = 0; i < overlaps.size(); ++i)
      if (overlaps[i].used &&
          reached[overlaps[i].a] != reached[overlaps[i].b] &&
          (next < 0 || weights[i] > weights[next]))
        next = static_cast<int>(i);
    if (next < 0) {
      unreached = static_cast<int>(
          std::find(reached.begin(), reached.end(), 0) - reached.begin());
      return false;
    }
    const Overlap &overlap = overlaps[next];
    if (reached[overlap.a]) {
      rotations[overlap.b] = rotations[overlap.a] * overlap.aFromB;
      reached[overlap.b] = 1;
    } else {
      rotations[overlap.a] = rotations[overlap.b] * overlap.aFromB.transpose();
      reached[overlap.a] = 1;
    }
  }
  return true;
}

double costOf(const std::vector<Overlap> &overlaps,
              const std::vector<Mat3> &rotations) {
  double cost = 0.0;
  for (const Overlap &overlap : overlaps)
    if (overlap.used)
      for (size_t i = 0; i < overlap.inA.size(); ++i)
        cost += overlap.weight * (rotations[overlap.a] * overlap.inA[i] -
                                  rotations[overlap.b] * overlap.inB[i])
                                     .squaredNorm();
  return cost;
}

// All of it at once, so what goes round a ring closes rather than the last
// overlap taking all that accumulated on the way. The first camera stays put.
void refine(const std::vector<Overlap> &overlaps,
            std::vector<Mat3> &rotations) {
  const int cameras = static_cast<int>(rotations.size());
  const int unknowns = (cameras - 1) * 3;
  if (unknowns <= 0)
    return;
  double damping = 1e-6;
  double cost = costOf(overlaps, rotations);
  for (int iteration = 0; iteration < 50; ++iteration) {
    Eigen::MatrixXd normal = Eigen::MatrixXd::Zero(unknowns, unknowns);
    Eigen::VectorXd gradient = Eigen::VectorXd::Zero(unknowns);
    for (const Overlap &overlap : overlaps) {
      if (!overlap.used)
        continue;
      const int ia = (overlap.a - 1) * 3;
      const int ib = (overlap.b - 1) * 3;
      for (size_t i = 0; i < overlap.inA.size(); ++i) {
        const Vec3 pa = rotations[overlap.a] * overlap.inA[i];
        const Vec3 pb = rotations[overlap.b] * overlap.inB[i];
        const Vec3 residual = pa - pb;
        const double w = overlap.weight;
        const Mat3 ja = -skew(pa);
        const Mat3 jb = skew(pb);
        if (ia >= 0) {
          normal.block<3, 3>(ia, ia) += w * ja.transpose() * ja;
          gradient.segment<3>(ia) += w * ja.transpose() * residual;
        }
        if (ib >= 0) {
          normal.block<3, 3>(ib, ib) += w * jb.transpose() * jb;
          gradient.segment<3>(ib) += w * jb.transpose() * residual;
        }
        if (ia >= 0 && ib >= 0) {
          normal.block<3, 3>(ia, ib) += w * ja.transpose() * jb;
          normal.block<3, 3>(ib, ia) += w * jb.transpose() * ja;
        }
      }
    }
    bool improved = false;
    while (damping < 1e6) {
      Eigen::MatrixXd damped = normal;
      damped.diagonal().array() += damping;
      const Eigen::VectorXd step = damped.ldlt().solve(-gradient);
      std::vector<Mat3> tried = rotations;
      for (int c = 1; c < cameras; ++c) {
        const Vec3 turn = step.segment<3>((c - 1) * 3);
        const double angle = turn.norm();
        if (angle > 0.0)
          tried[c] = Eigen::AngleAxisd(angle, turn / angle).toRotationMatrix() *
                     tried[c];
      }
      const double triedCost = costOf(overlaps, tried);
      if (triedCost < cost) {
        const double gain = cost - triedCost;
        rotations = std::move(tried);
        cost = triedCost;
        damping = std::max(damping * 0.25, 1e-9);
        improved = gain > 1e-14 * std::max(cost, 1e-12);
        break;
      }
      damping *= 8.0;
    }
    if (!improved)
      break;
  }
  for (Mat3 &rotation : rotations)
    rotation = Eigen::Quaterniond(rotation).normalized().toRotationMatrix();
}

double rmsOf(const Overlap &overlap, const std::vector<Mat3> &rotations) {
  if (overlap.inA.empty())
    return 0.0;
  double sum = 0.0;
  for (size_t i = 0; i < overlap.inA.size(); ++i)
    sum += (rotations[overlap.a] * overlap.inA[i] -
            rotations[overlap.b] * overlap.inB[i])
               .squaredNorm();
  return std::sqrt(sum / static_cast<double>(overlap.inA.size())) * kDegrees;
}

} // namespace

PhRigSolution phSolveRigRotations(int cameraCount,
                                  const std::vector<PhRigRayPairs> &pairs,
                                  const PhRigOptions &options) {
  PhRigSolution solution;
  if (cameraCount <= 0) {
    solution.error = "There are no cameras.";
    return solution;
  }
  std::vector<Overlap> overlaps;
  for (const PhRigRayPairs &given : pairs) {
    if (given.a == given.b || given.a < 0 || given.b < 0 ||
        given.a >= cameraCount || given.b >= cameraCount)
      continue;
    overlaps.push_back(agreementOf(given, options));
  }

  double agreedAcross = 0.0;
  int inUse = 0;
  for (const Overlap &overlap : overlaps)
    if (overlap.used) {
      agreedAcross += static_cast<double>(overlap.inA.size());
      ++inUse;
    }
  for (Overlap &overlap : overlaps)
    if (overlap.used)
      overlap.weight =
          agreedAcross / inUse / static_cast<double>(overlap.inA.size());

  std::vector<Mat3> rotations;
  std::vector<char> needed(overlaps.size(), 0);
  while (true) {
    std::vector<double> weights;
    for (const Overlap &overlap : overlaps)
      weights.push_back(static_cast<double>(overlap.inA.size()));
    int unreached = 0;
    if (!spanningRotations(cameraCount, overlaps, weights, rotations,
                           unreached)) {
      solution.error = std::format(
          "Camera {} shares nothing that can be told apart with the others.",
          unreached + 1);
      break;
    }
    refine(overlaps, rotations);
    solution.solved = true;

    // An overlap can be wrong in full agreement with itself: a repeating
    // pattern matched one window along. Solved along with it, the error spreads
    // around the ring, but furthest from where it came from it is shared by
    // others too, so the overlap it came from stands out against what they
    // have. A ring that will not close because of parallax has the same in all
    // of them, and nothing stands out. With one way round and one wrong overlap
    // nothing says which it is either, and its error is left shared out.
    std::vector<double> errors;
    for (const Overlap &overlap : overlaps)
      if (overlap.used)
        errors.push_back(rmsOf(overlap, rotations));
    if (errors.empty())
      break;
    std::ranges::nth_element(errors, errors.begin() + errors.size() / 2);
    const double typical = errors[errors.size() / 2];
    int worst = -1;
    double worstError =
        std::max(3.0 * typical, 0.5 * static_cast<double>(options.tolerance));
    for (size_t i = 0; i < overlaps.size(); ++i) {
      if (!overlaps[i].used || needed[i])
        continue;
      const double error = rmsOf(overlaps[i], rotations);
      if (error > worstError) {
        worstError = error;
        worst = static_cast<int>(i);
      }
    }
    if (worst < 0)
      break;
    // Unless it is all that joins some camera on.
    overlaps[worst].used = false;
    std::vector<Mat3> without;
    if (!spanningRotations(cameraCount, overlaps, weights, without,
                           unreached)) {
      overlaps[worst].used = true;
      needed[worst] = 1;
    }
  }

  double sum = 0.0;
  for (Overlap &overlap : overlaps) {
    PhRigOverlapReport report;
    report.a = overlap.a;
    report.b = overlap.b;
    report.pairs = overlap.pairs;
    report.agreed = static_cast<int>(overlap.inA.size());
    report.used = overlap.used;
    if (solution.solved && overlap.used) {
      const double rms = rmsOf(overlap, rotations);
      report.rmsDegrees = static_cast<float>(rms);
      sum += rms * rms * report.agreed;
      solution.pairsUsed += report.agreed;
    }
    solution.overlaps.push_back(report);
  }
  if (!solution.solved)
    return solution;

  solution.rmsDegrees =
      solution.pairsUsed > 0
          ? static_cast<float>(std::sqrt(sum / solution.pairsUsed))
          : 0.0f;
  for (const Mat3 &rotation : rotations)
    solution.rotations.emplace_back(Eigen::Quaternionf(
        Eigen::Quaterniond(rotation).normalized().cast<float>()));
  return solution;
}

std::vector<PhVector3f>
phSolveRigGains(int cameraCount,
                const std::vector<PhRigOverlapColour> &overlaps) {
  // From Brown & Lowe, with little to hold the gains to 1 but that there be an
  // answer: it is the agreement that is wanted here.
  constexpr double kDifference = 1.0 / (3.0 * 3.0);
  constexpr double kFromOne = 1.0;
  std::vector<PhVector3f> gains(std::max(cameraCount, 0),
                                PhVector3f(1.0f, 1.0f, 1.0f));
  if (cameraCount <= 0)
    return gains;
  for (int channel = 0; channel < 3; ++channel) {
    Eigen::MatrixXd normal = Eigen::MatrixXd::Zero(cameraCount, cameraCount);
    Eigen::VectorXd right = Eigen::VectorXd::Zero(cameraCount);
    for (const PhRigOverlapColour &overlap : overlaps) {
      if (overlap.a < 0 || overlap.b < 0 || overlap.a >= cameraCount ||
          overlap.b >= cameraCount || overlap.a == overlap.b ||
          overlap.count <= 0.0)
        continue;
      const double ma = overlap.meanA.toEigen()[channel];
      const double mb = overlap.meanB.toEigen()[channel];
      const double n = overlap.count;
      normal(overlap.a, overlap.a) += n * (ma * ma * kDifference + kFromOne);
      normal(overlap.b, overlap.b) += n * (mb * mb * kDifference + kFromOne);
      normal(overlap.a, overlap.b) -= n * ma * mb * kDifference;
      normal(overlap.b, overlap.a) -= n * ma * mb * kDifference;
      right(overlap.a) += n * kFromOne;
      right(overlap.b) += n * kFromOne;
    }
    for (int c = 0; c < cameraCount; ++c)
      if (normal(c, c) <= 0.0) {
        normal(c, c) = 1.0;
        right(c) = 1.0;
      }
    const Eigen::VectorXd solved = normal.ldlt().solve(right);
    for (int c = 0; c < cameraCount; ++c)
      gains[c].toEigen()[channel] =
          static_cast<float>(std::clamp(solved(c), 0.25, 4.0));
  }
  return gains;
}
