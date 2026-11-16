#include "calibration/PhTwoView.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <random>

#include <Eigen/Dense>

namespace {

using Mat3 = Eigen::Matrix3d;
using Vec2 = Eigen::Vector2d;
using Vec3 = Eigen::Vector3d;

constexpr size_t kFewestPairs = 50;
// Pairs the refinement looks at: thousands say all a two-view geometry can.
constexpr size_t kMostRefined = 4000;
// A scan reads to a tenth of a pixel or so; nothing is surer than that.
constexpr double kLeastGrain = 0.1;

Mat3 skew(const Vec3 &v) {
  Mat3 m;
  m << 0, -v.z(), v.y(), v.z(), 0, -v.x(), -v.y(), v.x(), 0;
  return m;
}

Mat3 rotationExp(const Vec3 &v) {
  const double angle = v.norm();
  return angle < 1e-12 ? Mat3::Identity()
                       : Mat3(Eigen::AngleAxisd(angle, v / angle));
}

Mat3 lensMatrix(double fx, double fy, double cx, double cy) {
  Mat3 k;
  k << fx, 0, cx, 0, fy, cy, 0, 0, 1;
  return k;
}

Mat3 lensMatrix(const PhCameraIntrinsics &k) {
  return lensMatrix(k.fx, k.fy, k.cx, k.cy);
}

// Where a place would be seen through a lens with no bending: undoes what the
// lens bends, so a pinhole holds.
Vec2 straightened(const PhCameraIntrinsics &lens, const PhVector2f &pixel) {
  if (!lens.hasDistortion())
    return Vec2(pixel.x(), pixel.y());
  const PhVector3f ray = lens.deproject(pixel.x(), pixel.y(), 1.0f);
  return Vec2(lens.fx * ray.x() + lens.cx, lens.fy * ray.y() + lens.cy);
}

double sampson(const Mat3 &F, const Vec2 &p, const Vec2 &q) {
  const Vec3 ph(p.x(), p.y(), 1.0);
  const Vec3 qh(q.x(), q.y(), 1.0);
  const Vec3 Fp = F * ph;
  const Vec3 Ftq = F.transpose() * qh;
  const double e = qh.dot(Fp);
  const double d =
      Fp.x() * Fp.x() + Fp.y() * Fp.y() + Ftq.x() * Ftq.x() + Ftq.y() * Ftq.y();
  return d > 0.0 ? std::abs(e) / std::sqrt(d) : 1e30;
}

// Moves points to have their middle at the origin and a mean distance of √2.
Mat3 conditioning(const std::vector<Vec2> &points,
                  const std::vector<size_t> &which) {
  Vec2 mean = Vec2::Zero();
  for (size_t i : which)
    mean += points[i];
  mean /= static_cast<double>(which.size());
  double spread = 0.0;
  for (size_t i : which)
    spread += (points[i] - mean).norm();
  spread /= static_cast<double>(which.size());
  const double s = spread > 0.0 ? std::sqrt(2.0) / spread : 1.0;
  Mat3 T;
  T << s, 0, -s * mean.x(), 0, s, -s * mean.y(), 0, 0, 1;
  return T;
}

// The eight-point fit, conditioned, through these pairs.
bool fundamentalThrough(const std::vector<Vec2> &p, const std::vector<Vec2> &q,
                        const std::vector<size_t> &which, Mat3 &F) {
  const Mat3 T1 = conditioning(p, which);
  const Mat3 T2 = conditioning(q, which);
  Eigen::MatrixXd A(which.size(), 9);
  for (size_t r = 0; r < which.size(); ++r) {
    const Vec3 a = T1 * Vec3(p[which[r]].x(), p[which[r]].y(), 1.0);
    const Vec3 b = T2 * Vec3(q[which[r]].x(), q[which[r]].y(), 1.0);
    A.row(static_cast<Eigen::Index>(r)) << b.x() * a.x(), b.x() * a.y(), b.x(),
        b.y() * a.x(), b.y() * a.y(), b.y(), a.x(), a.y(), 1.0;
  }
  Eigen::JacobiSVD<Eigen::MatrixXd> svd(A, Eigen::ComputeFullV);
  const Eigen::VectorXd f = svd.matrixV().col(8);
  Mat3 G;
  G << f(0), f(1), f(2), f(3), f(4), f(5), f(6), f(7), f(8);
  Eigen::JacobiSVD<Mat3> rank(G, Eigen::ComputeFullU | Eigen::ComputeFullV);
  Vec3 s = rank.singularValues();
  s(2) = 0.0;
  G = rank.matrixU() * s.asDiagonal() * rank.matrixV().transpose();
  F = T2.transpose() * G * T1;
  const double norm = F.norm();
  if (!std::isfinite(norm) || norm <= 0.0)
    return false;
  F /= norm;
  return true;
}

bool homographyThrough(const std::vector<Vec2> &p, const std::vector<Vec2> &q,
                       const std::vector<size_t> &which, Mat3 &H) {
  const Mat3 T1 = conditioning(p, which);
  const Mat3 T2 = conditioning(q, which);
  Eigen::MatrixXd A(which.size() * 2, 9);
  for (size_t r = 0; r < which.size(); ++r) {
    const Vec3 a = T1 * Vec3(p[which[r]].x(), p[which[r]].y(), 1.0);
    const Vec3 b = T2 * Vec3(q[which[r]].x(), q[which[r]].y(), 1.0);
    const auto row = static_cast<Eigen::Index>(r * 2);
    A.row(row) << -a.x(), -a.y(), -1, 0, 0, 0, b.x() * a.x(), b.x() * a.y(),
        b.x();
    A.row(row + 1) << 0, 0, 0, -a.x(), -a.y(), -1, b.y() * a.x(), b.y() * a.y(),
        b.y();
  }
  Eigen::JacobiSVD<Eigen::MatrixXd> svd(A, Eigen::ComputeFullV);
  const Eigen::VectorXd h = svd.matrixV().col(8);
  Mat3 G;
  G << h(0), h(1), h(2), h(3), h(4), h(5), h(6), h(7), h(8);
  H = T2.inverse() * G * T1;
  return std::isfinite(H.norm()) && std::abs(H(2, 2)) > 0.0;
}

double transfer(const Mat3 &H, const Vec2 &p, const Vec2 &q) {
  const Vec3 m = H * Vec3(p.x(), p.y(), 1.0);
  if (std::abs(m.z()) < 1e-12)
    return 1e30;
  return (m.head<2>() / m.z() - q).norm();
}

std::vector<size_t> pick(std::mt19937 &random, size_t from, size_t count) {
  std::vector<size_t> chosen;
  std::uniform_int_distribution<size_t> any(0, from - 1);
  while (chosen.size() < count) {
    const size_t i = any(random);
    if (std::find(chosen.begin(), chosen.end(), i) == chosen.end())
      chosen.push_back(i);
  }
  return chosen;
}

PhMatrix3f toPh(const Mat3 &m) {
  PhMatrix3f out = PhMatrix3f::Identity();
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c)
      out(r, c) = static_cast<float>(m(r, c));
  return out;
}

PhFundamentalFit fitFundamental(const std::vector<Vec2> &p,
                                const std::vector<Vec2> &q, double tolerance,
                                int attempts) {
  PhFundamentalFit fit;
  if (p.size() != q.size() || p.size() < 8) {
    fit.error = "two views need at least 8 places seen in both";
    return fit;
  }
  std::mt19937 random(5);
  const auto inliersOf = [&](const auto &error) {
    std::vector<uint8_t> in(p.size(), 0);
    size_t count = 0;
    for (size_t i = 0; i < p.size(); ++i)
      if (error(i) <= tolerance) {
        in[i] = 1;
        ++count;
      }
    return std::pair(std::move(in), count);
  };

  // Until what has been found is all but certainly the best there is: the
  // more of the places it agrees with, the fewer samples could have missed
  // a better one.
  const double share = static_cast<double>(p.size());
  Mat3 best;
  size_t bestCount = 0;
  int needed = attempts;
  for (int attempt = 0; attempt < std::min(attempts, needed); ++attempt) {
    Mat3 F;
    if (!fundamentalThrough(p, q, pick(random, p.size(), 8), F))
      continue;
    const auto [in, count] =
        inliersOf([&](size_t i) { return sampson(F, p[i], q[i]); });
    if (count > bestCount) {
      bestCount = count;
      best = F;
      needed = phRansacAttempts(static_cast<double>(count) / share, 8);
    }
  }
  if (bestCount < 8) {
    fit.error = "no geometry fits the places";
    return fit;
  }
  // Through everything that agrees, twice: the first fit takes in more.
  Mat3 F = best;
  for (int pass = 0; pass < 2; ++pass) {
    const auto [in, count] =
        inliersOf([&](size_t i) { return sampson(F, p[i], q[i]); });
    std::vector<size_t> which;
    for (size_t i = 0; i < in.size(); ++i)
      if (in[i])
        which.push_back(i);
    Mat3 refit;
    if (which.size() >= 8 && fundamentalThrough(p, q, which, refit))
      F = refit;
  }
  auto [in, count] =
      inliersOf([&](size_t i) { return sampson(F, p[i], q[i]); });
  double sum = 0.0;
  for (size_t i = 0; i < p.size(); ++i)
    if (in[i])
      sum += std::pow(sampson(F, p[i], q[i]), 2);

  // As many of them on one homography means a plane.
  size_t flatCount = 0;
  int flatNeeded = attempts / 2;
  for (int attempt = 0; attempt < std::min(attempts / 2, flatNeeded);
       ++attempt) {
    Mat3 H;
    if (!homographyThrough(p, q, pick(random, p.size(), 4), H))
      continue;
    const size_t on =
        inliersOf([&](size_t i) { return transfer(H, p[i], q[i]); }).second;
    if (on > flatCount) {
      flatCount = on;
      flatNeeded = phRansacAttempts(static_cast<double>(on) / share, 4);
    }
  }

  fit.found = true;
  fit.F = toPh(F);
  fit.inliers = std::move(in);
  fit.inlierCount = count;
  fit.rms = count > 0 ? std::sqrt(sum / static_cast<double>(count)) : 0.0;
  fit.flat = static_cast<double>(flatCount) >= 0.9 * static_cast<double>(count);
  return fit;
}

// What is being solved for the second view's relation to the first: a turn, a
// direction to it, and as much of its lens as is unknown.
struct Unknowns {
  Mat3 R0;
  Vec3 t0;               // unit
  Vec3 across1, across2; // unit, square to t0 and each other
  double f0 = 0.0, cy0 = 0.0;
  bool focal = false, centre = false;

  int count() const { return 5 + (focal ? 1 : 0) + (centre ? 1 : 0); }

  struct Value {
    Mat3 R;
    Vec3 t;
    double f;
    double cy;
  };
  Value at(const Eigen::VectorXd &x) const {
    Value v;
    v.R = rotationExp(x.segment<3>(0)) * R0;
    v.t = (t0 + x(3) * across1 + x(4) * across2).normalized();
    int k = 5;
    v.f = focal ? f0 * std::exp(x(k++)) : f0;
    v.cy = centre ? cy0 + x(k) : cy0;
    return v;
  }
};

Mat3 fundamentalOf(const Unknowns::Value &v, const Mat3 &K1inverse,
                   double cx2) {
  const Mat3 K2 = lensMatrix(v.f, v.f, cx2, v.cy);
  return K2.inverse().transpose() * skew(v.t) * v.R * K1inverse;
}

// Of the four ways an essential matrix can be taken apart, the one that has
// the places in front of both views.
bool poseOf(const Mat3 &E, const std::vector<Vec3> &rays1,
            const std::vector<Vec3> &rays2, Mat3 &R, Vec3 &t) {
  Eigen::JacobiSVD<Mat3> svd(E, Eigen::ComputeFullU | Eigen::ComputeFullV);
  Mat3 U = svd.matrixU();
  Mat3 V = svd.matrixV();
  if (U.determinant() < 0.0)
    U = -U;
  if (V.determinant() < 0.0)
    V = -V;
  Mat3 W;
  W << 0, -1, 0, 1, 0, 0, 0, 0, 1;
  const std::array<Mat3, 2> turns = {U * W * V.transpose(),
                                     U * W.transpose() * V.transpose()};
  const Vec3 u = U.col(2);
  size_t bestInFront = 0;
  for (const Mat3 &turn : turns)
    for (const Vec3 &along : {u, Vec3(-u)}) {
      const Vec3 centre = -turn.transpose() * along;
      size_t inFront = 0;
      for (size_t i = 0; i < rays1.size(); ++i) {
        const Vec3 &a = rays1[i];
        const Vec3 b = turn.transpose() * rays2[i];
        const double aa = a.dot(a), ab = a.dot(b), bb = b.dot(b);
        const double ac = a.dot(centre), bc = b.dot(centre);
        const double d = aa * bb - ab * ab;
        if (d <= 1e-12 * aa * bb)
          continue;
        const double s = (ac * bb - ab * bc) / d;
        const double r = (ab * ac - aa * bc) / d;
        inFront += s > 0.0 && r > 0.0 ? 1 : 0;
      }
      if (inFront > bestInFront) {
        bestInFront = inFront;
        R = turn;
        t = along;
      }
    }
  return bestInFront > rays1.size() / 2;
}

} // namespace

PhFundamentalFit phFitFundamental(const std::vector<PhVector2f> &first,
                                  const std::vector<PhVector2f> &second,
                                  float tolerance, int attempts) {
  std::vector<Vec2> p, q;
  p.reserve(first.size());
  q.reserve(second.size());
  for (const PhVector2f &v : first)
    p.emplace_back(v.x(), v.y());
  for (const PhVector2f &v : second)
    q.emplace_back(v.x(), v.y());
  return fitFundamental(p, q, tolerance, attempts);
}

PhTwoViewSolution phSolveTwoViews(const std::vector<PhVector2f> &first,
                                  const std::vector<PhVector2f> &second,
                                  const PhTwoViewOptions &options) {
  PhTwoViewSolution solution;
  solution.pairs = first.size();
  if (first.size() != second.size() || first.size() < kFewestPairs) {
    solution.error = std::format(
        "two views need at least {} places seen in both", kFewestPairs);
    return solution;
  }
  if (!options.first.isValid() || options.second.width <= 0 ||
      options.second.height <= 0) {
    solution.error = "the first view's lens is not known";
    return solution;
  }
  if (!options.solveFocal && !options.second.isValid()) {
    solution.error = "the second view's lens is not known";
    return solution;
  }
  if (!(options.baseline > 0.0f)) {
    solution.error = "the distance between the two views is not given";
    return solution;
  }

  // Each lens's bending undone: pinholes from here on.
  std::vector<Vec2> p, q;
  p.reserve(first.size());
  q.reserve(second.size());
  for (size_t i = 0; i < first.size(); ++i) {
    p.push_back(straightened(options.first, first[i]));
    q.push_back(options.solveFocal ? Vec2(second[i].x(), second[i].y())
                                   : straightened(options.second, second[i]));
  }
  const PhFundamentalFit fit = fitFundamental(p, q, options.tolerance, 400);
  if (!fit.found) {
    solution.error = fit.error;
    return solution;
  }
  if (fit.inlierCount < kFewestPairs) {
    solution.error = std::format("only {} of {} places agree on any geometry",
                                 fit.inlierCount, first.size());
    return solution;
  }
  if (fit.flat) {
    solution.error = "the places lie on one flat surface, which does not say "
                     "where the views are: scan something with depth, such "
                     "as a corner";
    return solution;
  }

  const Mat3 F = fit.F.toEigen().cast<double>();
  const Mat3 K1 = lensMatrix(options.first);
  const Mat3 K1inverse = K1.inverse();
  const double width = options.second.width;
  const double height = options.second.height;
  const double cx2 = options.second.cx;

  // The second's lens, where it is unknown: those that make the geometry an
  // essential matrix (two equal singular values), searched for. More than one
  // can: each is tried.
  struct Seed {
    double f;
    double cy;
    double cost;
  };
  std::vector<Seed> seeds;
  if (options.solveFocal || options.solveCentreY) {
    const int focals = options.solveFocal ? 120 : 1;
    const int centres = options.solveCentreY ? 121 : 1;
    const auto focalAt = [&](int i) {
      return options.solveFocal
                 ? 0.25 * width *
                       std::pow(24.0, i / static_cast<double>(focals - 1))
                 : static_cast<double>(options.second.fx);
    };
    const auto centreAt = [&](int j) {
      return options.solveCentreY
                 ? -1.5 * height + 4.0 * height * j / (centres - 1)
                 : static_cast<double>(options.second.cy);
    };
    std::vector<double> cost(static_cast<size_t>(focals) * centres);
    for (int i = 0; i < focals; ++i)
      for (int j = 0; j < centres; ++j) {
        const Mat3 K2 = lensMatrix(focalAt(i), focalAt(i), cx2, centreAt(j));
        const Eigen::Vector3d s =
            Eigen::JacobiSVD<Mat3>(K2.transpose() * F * K1).singularValues();
        cost[static_cast<size_t>(i) * centres + j] =
            (s(0) - s(1)) / std::max(s(0), 1e-30);
      }
    // The valleys: no lower neighbour.
    for (int i = 0; i < focals; ++i)
      for (int j = 0; j < centres; ++j) {
        const double here = cost[static_cast<size_t>(i) * centres + j];
        bool lowest = true;
        for (int di = -1; di <= 1 && lowest; ++di)
          for (int dj = -1; dj <= 1 && lowest; ++dj) {
            const int a = i + di, b = j + dj;
            if ((di || dj) && a >= 0 && b >= 0 && a < focals && b < centres)
              lowest = cost[static_cast<size_t>(a) * centres + b] >= here;
          }
        if (lowest)
          seeds.push_back({focalAt(i), centreAt(j), here});
      }
    std::sort(seeds.begin(), seeds.end(),
              [](const Seed &a, const Seed &b) { return a.cost < b.cost; });
    if (seeds.size() > 6)
      seeds.resize(6);
  } else {
    seeds.push_back({options.second.fx, options.second.cy, 0.0});
  }

  // Rays of the places that agree, a spread-out few thousand of them.
  std::vector<size_t> used;
  for (size_t i = 0; i < fit.inliers.size(); ++i)
    if (fit.inliers[i])
      used.push_back(i);
  if (used.size() > kMostRefined) {
    std::vector<size_t> fewer;
    for (size_t k = 0; k < kMostRefined; ++k)
      fewer.push_back(used[k * used.size() / kMostRefined]);
    used = std::move(fewer);
  }

  // From each, everything at once, against how far each pair is from
  // agreeing.
  struct Refined {
    Unknowns unknowns;
    Eigen::VectorXd x;
    Eigen::MatrixXd J;
    double rms = 0.0;
  };
  const auto refine = [&](const Seed &seed, Refined &out) {
    Unknowns &unknowns = out.unknowns;
    unknowns.focal = options.solveFocal;
    unknowns.centre = options.solveCentreY;
    unknowns.f0 = seed.f;
    unknowns.cy0 = seed.cy;
    const Mat3 K2 = lensMatrix(seed.f, seed.f, cx2, seed.cy);
    std::vector<Vec3> rays1, rays2;
    for (size_t i : used) {
      rays1.push_back(K1inverse * Vec3(p[i].x(), p[i].y(), 1.0));
      rays2.push_back(K2.inverse() * Vec3(q[i].x(), q[i].y(), 1.0));
    }
    if (!poseOf(K2.transpose() * F * K1, rays1, rays2, unknowns.R0,
                unknowns.t0))
      return false;
    unknowns.t0.normalize();
    unknowns.across1 = unknowns.t0.unitOrthogonal();
    unknowns.across2 = unknowns.t0.cross(unknowns.across1).normalized();

    const int n = unknowns.count();
    Eigen::VectorXd &x = out.x;
    x = Eigen::VectorXd::Zero(n);
    const auto residuals = [&](const Eigen::VectorXd &at) {
      const Mat3 G = fundamentalOf(unknowns.at(at), K1inverse, cx2);
      Eigen::VectorXd r(static_cast<Eigen::Index>(used.size()));
      for (size_t k = 0; k < used.size(); ++k)
        r(static_cast<Eigen::Index>(k)) = sampson(G, p[used[k]], q[used[k]]);
      return r;
    };
    Eigen::MatrixXd &J = out.J;
    const auto jacobian = [&](const Eigen::VectorXd &at,
                              const Eigen::VectorXd &here) {
      J.resize(here.size(), n);
      for (int k = 0; k < n; ++k) {
        Eigen::VectorXd moved = at;
        const double step = (unknowns.centre && k == n - 1) ? 1e-3 : 1e-7;
        moved(k) += step;
        J.col(k) = (residuals(moved) - here) / step;
      }
    };
    Eigen::VectorXd r = residuals(x);
    double current = r.squaredNorm();
    double lambda = 1e-3;
    for (int iteration = 0; iteration < 60; ++iteration) {
      jacobian(x, r);
      const Eigen::MatrixXd JtJ = J.transpose() * J;
      const Eigen::VectorXd Jtr = J.transpose() * r;
      Eigen::MatrixXd damped = JtJ;
      damped.diagonal() +=
          lambda * JtJ.diagonal() + Eigen::VectorXd::Constant(n, 1e-12);
      const Eigen::VectorXd next = x + damped.ldlt().solve(-Jtr);
      const Eigen::VectorXd nextR = residuals(next);
      const double nextCost = nextR.squaredNorm();
      if (std::isfinite(nextCost) && nextCost < current) {
        const double gain = current - nextCost;
        x = next;
        r = nextR;
        current = nextCost;
        lambda = std::max(lambda * 0.3, 1e-12);
        if (gain < 1e-12 * current)
          break;
      } else {
        lambda *= 8.0;
        if (lambda > 1e8)
          break;
      }
    }
    jacobian(x, r);
    out.rms = std::sqrt(current / static_cast<double>(used.size()));
    return std::isfinite(out.rms);
  };

  std::vector<Refined> answers;
  for (const Seed &seed : seeds) {
    Refined refined;
    if (refine(seed, refined))
      answers.push_back(std::move(refined));
  }
  if (answers.empty()) {
    solution.error = "the places are not in front of both views";
    return solution;
  }
  std::sort(answers.begin(), answers.end(),
            [](const Refined &a, const Refined &b) { return a.rms < b.rms; });
  const Refined &best = answers.front();
  const Unknowns::Value v = best.unknowns.at(best.x);
  solution.rms = best.rms;

  // Another lens that fits as well is as much the answer: where one stands
  // straight above the other, two do.
  for (size_t k = 1; k < answers.size(); ++k) {
    const Unknowns::Value w = answers[k].unknowns.at(answers[k].x);
    const bool apart =
        std::abs(w.f - v.f) > 2.0 * options.mostUncertainty * v.f ||
        std::abs(w.cy - v.cy) > 2.0 * options.mostUncertainty * height;
    if (apart && answers[k].rms <= 1.25 * best.rms + 0.02) {
      solution.error = std::format(
          "two lenses fit where the two stand as well as each other (a focal "
          "length of {:.0f} or {:.0f} px, a centre {:.0f} or {:.0f} px down): "
          "give the lens, or move one aside from the other",
          v.f, w.f, v.cy, w.cy);
      return solution;
    }
  }

  // How well the data pins down what was solved: some places to stand say
  // nothing of it, whatever is seen.
  if (best.unknowns.focal || best.unknowns.centre) {
    const double grain = std::max(solution.rms, kLeastGrain);
    const Eigen::MatrixXd JtJ = best.J.transpose() * best.J;
    Eigen::FullPivLU<Eigen::MatrixXd> lu(JtJ);
    if (!lu.isInvertible()) {
      solution.focalUncertainty = best.unknowns.focal ? 1e9 : 0.0;
      solution.centreUncertainty = best.unknowns.centre ? 1e9 : 0.0;
    } else {
      const Eigen::MatrixXd covariance = grain * grain * lu.inverse();
      int k = 5;
      if (best.unknowns.focal) {
        solution.focalUncertainty = std::sqrt(std::max(covariance(k, k), 0.0));
        ++k;
      }
      if (best.unknowns.centre)
        solution.centreUncertainty = std::sqrt(std::max(covariance(k, k), 0.0));
    }
    if (solution.focalUncertainty > options.mostUncertainty) {
      solution.error =
          "the focal length cannot be told from where the two stand: give it, "
          "or move one aside from the other";
      return solution;
    }
    if (solution.centreUncertainty > options.mostUncertainty * height) {
      solution.error = std::format(
          "the lens shift cannot be told from where the two stand (±{:.0f} "
          "px): give it, or move one aside from the other",
          solution.centreUncertainty);
      return solution;
    }
  }

  solution.second = options.second;
  solution.second.fx = solution.second.fy = static_cast<float>(v.f);
  solution.second.cy = static_cast<float>(v.cy);
  Eigen::Matrix4d pose = Eigen::Matrix4d::Identity();
  pose.topLeftCorner<3, 3>() = v.R;
  pose.topRightCorner<3, 1>() = v.t * static_cast<double>(options.baseline);
  for (int row = 0; row < 4; ++row)
    for (int column = 0; column < 4; ++column)
      solution.secondFromFirst(row, column) =
          static_cast<float>(pose(row, column));
  solution.inliers = fit.inlierCount;
  solution.solved = true;
  return solution;
}

int phRansacAttempts(double inlierShare, int sampleSize, double confidence) {
  constexpr int kMost = 1 << 24;
  inlierShare = std::clamp(inlierShare, 0.0, 1.0);
  if (inlierShare >= 1.0)
    return 1;
  const double allGood = std::pow(inlierShare, std::max(sampleSize, 1));
  // log1p: 1 - allGood is 1 in doubles long before allGood is zero, and the
  // answer would come out as minus infinity rather than as very many.
  const double perSample = std::log1p(-allGood);
  if (!(perSample < 0.0))
    return kMost;
  const double needed =
      std::log1p(-std::clamp(confidence, 0.0, 0.999999)) / perSample;
  return needed >= kMost ? kMost
                         : std::max(1, static_cast<int>(std::ceil(needed)));
}
