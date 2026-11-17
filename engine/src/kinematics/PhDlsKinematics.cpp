#include "kinematics/PhKinematicsProvider.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

#include <Eigen/Cholesky>
#include <Eigen/Geometry>

// Damped least squares: each step solves J dq = e for the stacked weighted
// errors of every target, damped by lambda so that a step near a singularity
// (an arm stretched straight) stays small rather than flying off. Lambda adapts
// as Levenberg-Marquardt's does -- shrinking while steps help, growing when one
// does not, which is then refused.
//
// A joint a step would push past its limit is held at it, and the step is
// solved again without that joint: clamping alone would waste every step that
// leans on a joint already at its end.

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

constexpr double kPi = std::numbers::pi;
// The largest step a joint takes at once (radians or metres): the error is
// linearised, and far from where it was measured the line is a poor guide.
constexpr double kMaxStep = 0.5;
constexpr double kInitialDamping = 1e-2;
constexpr double kMinDamping = 1e-6;
constexpr double kMaxDamping = 1e3;

double wrapAngle(double angle) {
  angle = std::remainder(angle, 2.0 * kPi);
  return angle <= -kPi ? angle + 2.0 * kPi : angle;
}

struct Frame {
  Vec3 p = Vec3::Zero();
  Quat r = Quat::Identity();
  Frame operator*(const Frame &child) const {
    return {p + r * child.p, r * child.r};
  }
};

struct Joint {
  PhKinematicJointType type;
  int parent;
  int coordinate; // the first, -1 when fixed
  int dof;
  Frame origin;
  Vec3 axis;
  Vec3 anchor;
  double lower;
  double upper;
  double twist;
  bool limited;
  double weight;
};

Quat fromRotationVector(const Vec3 &v) {
  const double angle = v.norm();
  return angle > 1e-12 ? Quat(Eigen::AngleAxisd(angle, v / angle))
                       : Quat::Identity();
}

// How far a rotation is from the identity, as an axis scaled by its angle.
Vec3 rotationVector(Quat q) {
  if (q.w() < 0.0)
    q.coeffs() = -q.coeffs();
  const Vec3 v = q.vec();
  const double s = v.norm();
  if (s < 1e-12)
    return 2.0 * v;
  return v * (2.0 * std::atan2(s, q.w()) / s);
}

class PhDlsSolver final : public PhKinematicsSolver {
public:
  explicit PhDlsSolver(const PhKinematicModel &model) {
    const std::vector<int> coordinates = model.coordinateIndices();
    for (size_t i = 0; i < model.joints.size(); ++i) {
      const PhKinematicJoint &source = model.joints[i];
      _joints.push_back(
          {source.type, source.parent, coordinates[i], source.dof(),
           Frame{source.origin.position.toEigen(),
                 source.origin.rotation.toEigen().normalized()},
           source.axis.toEigen().normalized(), source.anchor.toEigen(),
           source.lower, source.upper, source.twist, source.limited(),
           source.weight > 1e-9 ? source.weight : 1.0});
      for (int d = 0; d < source.dof(); ++d)
        _movers.push_back(i);
    }
  }

  PhIkResult solve(const PhIkRequest &request) override;

private:
  std::vector<Joint> _joints;
  std::vector<size_t> _movers; // joint index of each coordinate

  int coordinateCount() const { return static_cast<int>(_movers.size()); }

  struct Evaluation {
    std::vector<Frame> base; // each joint's frame before its own motion
    std::vector<Frame> link;
    Eigen::VectorXd error; // weighted, six rows per target
    double cost = 0.0;
    double positionError = 0.0;
    double rotationError = 0.0;
  };

  struct Targets {
    std::vector<PhIkTarget> list;
    double length = 1.0; // what makes a radian comparable with a metre
  };

  Eigen::VectorXd clamped(Eigen::VectorXd q) const {
    for (const Joint &joint : _joints) {
      if (!joint.limited || joint.coordinate < 0)
        continue;
      if (joint.dof == 1) {
        q[joint.coordinate] =
            std::clamp(q[joint.coordinate], joint.lower, joint.upper);
        continue;
      }
      // A ball turns no further than its cone (and twist) from its zero.
      auto turn = q.segment<3>(joint.coordinate);
      turn = phLimitBallTurn(PhVector3d(Vec3(turn)), joint.upper, joint.twist,
                             PhVector3d(joint.axis))
                 .toEigen();
    }
    return q;
  }

  // `q` moved by a step: added for a joint of one coordinate; for a ball, the
  // turn about its own axes composed after the one it has, as the Jacobian's
  // columns measured it.
  Eigen::VectorXd stepped(const Eigen::VectorXd &q,
                          const Eigen::VectorXd &dq) const {
    Eigen::VectorXd out = q + dq;
    for (const Joint &joint : _joints)
      if (joint.dof == 3) {
        const Eigen::Index c = joint.coordinate;
        out.segment<3>(c) =
            rotationVector(fromRotationVector(q.segment<3>(c)) *
                           fromRotationVector(dq.segment<3>(c)));
      }
    return out;
  }

  void evaluate(const Eigen::VectorXd &q, const Targets &targets,
                Evaluation &out) const {
    const size_t count = _joints.size();
    out.base.resize(count);
    out.link.resize(count);
    for (size_t i = 0; i < count; ++i) {
      const Joint &joint = _joints[i];
      out.base[i] = joint.parent >= 0 ? out.link[joint.parent] * joint.origin
                                      : joint.origin;
      Frame motion;
      if (joint.dof == 3) {
        motion.r = fromRotationVector(q.segment<3>(joint.coordinate));
        motion.p = joint.anchor - motion.r * joint.anchor;
      } else if (joint.coordinate >= 0) {
        const double value = q[joint.coordinate];
        if (joint.type == PhKinematicJointType::Revolute) {
          motion.r = Quat(Eigen::AngleAxisd(value, joint.axis));
          motion.p = joint.anchor - motion.r * joint.anchor;
        } else {
          motion.p = joint.axis * value;
        }
      }
      out.link[i] = out.base[i] * motion;
    }

    out.error.resize(static_cast<Eigen::Index>(targets.list.size() * 6));
    out.positionError = 0.0;
    out.rotationError = 0.0;
    for (size_t t = 0; t < targets.list.size(); ++t) {
      const PhIkTarget &target = targets.list[t];
      const Frame &at = out.link[target.link];
      const Vec3 dp = target.position.toEigen() - at.p;
      const Vec3 dr = rotationVector(target.rotation.toEigen().normalized() *
                                     at.r.inverse());
      const auto row = static_cast<Eigen::Index>(t * 6);
      out.error.segment<3>(row) = dp * target.positionWeight;
      out.error.segment<3>(row + 3) =
          dr * (target.rotationWeight * targets.length);
      if (target.positionWeight > 0.0)
        out.positionError = std::max(out.positionError, dp.norm());
      if (target.rotationWeight > 0.0)
        out.rotationError = std::max(out.rotationError, dr.norm());
    }
    out.cost = out.error.squaredNorm();
  }

  Eigen::MatrixXd jacobian(const Evaluation &at, const Targets &targets) const {
    Eigen::MatrixXd j = Eigen::MatrixXd::Zero(
        static_cast<Eigen::Index>(targets.list.size() * 6), coordinateCount());
    for (size_t t = 0; t < targets.list.size(); ++t) {
      const PhIkTarget &target = targets.list[t];
      const Vec3 tip = at.link[target.link].p;
      const auto row = static_cast<Eigen::Index>(t * 6);
      const double rotationScale = target.rotationWeight * targets.length;
      for (int i = target.link; i >= 0; i = _joints[i].parent) {
        const Joint &joint = _joints[i];
        if (joint.coordinate < 0)
          continue;
        const Frame &base = at.base[i];
        if (joint.dof == 3) {
          // About each of the link's own axes, through the anchor.
          const Vec3 anchor = base.p + base.r * joint.anchor;
          for (int k = 0; k < 3; ++k) {
            const Vec3 axis = at.link[i].r * Vec3::Unit(k);
            j.block<3, 1>(row, joint.coordinate + k) =
                axis.cross(tip - anchor) * target.positionWeight;
            j.block<3, 1>(row + 3, joint.coordinate + k) = axis * rotationScale;
          }
          continue;
        }
        const Vec3 axis = base.r * joint.axis;
        if (joint.type == PhKinematicJointType::Revolute) {
          const Vec3 anchor = base.p + base.r * joint.anchor;
          j.block<3, 1>(row, joint.coordinate) =
              axis.cross(tip - anchor) * target.positionWeight;
          j.block<3, 1>(row + 3, joint.coordinate) = axis * rotationScale;
        } else {
          j.block<3, 1>(row, joint.coordinate) = axis * target.positionWeight;
        }
      }
    }
    return j;
  }

  bool reached(const Evaluation &at, const PhIkRequest &request) const {
    return at.positionError <= request.positionTolerance &&
           at.rotationError <= request.rotationTolerance;
  }

  // One descent from `start`; returns the coordinates it ended on.
  Eigen::VectorXd descend(Eigen::VectorXd q, const Targets &targets,
                          const PhIkRequest &request, Evaluation &at,
                          int &iterations) const {
    const int n = coordinateCount();
    q = clamped(std::move(q));
    evaluate(q, targets, at);
    if (n == 0)
      return q;
    double damping = kInitialDamping;
    Evaluation next;
    for (int step = 0; step < request.maxIterations; ++step) {
      if (reached(at, request))
        break;
      ++iterations;
      const Eigen::MatrixXd j = jacobian(at, targets);
      // A held joint goes onto the limit it crossed; the others are solved
      // for what that leaves of the error.
      std::vector<bool> held(static_cast<size_t>(n), false);
      Eigen::VectorXd forced = Eigen::VectorXd::Zero(n);
      Eigen::VectorXd candidate = q;
      for (int pass = 0; pass <= n; ++pass) {
        // Weighted: a joint that costs w moves 1/w as readily -- solved for
        // the motion scaled by w, then scaled back.
        Eigen::MatrixXd free = j;
        for (int c = 0; c < n; ++c)
          if (held[c])
            free.col(c).setZero();
          else
            free.col(c) /= _joints[_movers[c]].weight;
        Eigen::MatrixXd a = free * free.transpose();
        a.diagonal().array() += damping * damping;
        Eigen::VectorXd dq =
            free.transpose() * a.ldlt().solve(at.error - j * forced);
        for (int c = 0; c < n; ++c)
          dq[c] /= _joints[_movers[c]].weight;
        dq += forced;
        const double largest = dq.cwiseAbs().maxCoeff();
        if (largest > kMaxStep)
          dq *= kMaxStep / largest;
        candidate = stepped(q, dq);
        bool newlyHeld = false;
        for (int c = 0; c < n; ++c) {
          const Joint &joint = _joints[_movers[c]];
          // A ball's limit is a cone, met by clamping the step afterwards.
          if (held[c] || !joint.limited || joint.dof != 1)
            continue;
          if (candidate[c] < joint.lower || candidate[c] > joint.upper) {
            held[c] = true;
            forced[c] =
                std::clamp(candidate[c], joint.lower, joint.upper) - q[c];
            newlyHeld = true;
          }
        }
        if (!newlyHeld)
          break;
      }
      candidate = clamped(std::move(candidate));
      evaluate(candidate, targets, next);
      if (next.cost < at.cost) {
        const bool stalled = at.cost - next.cost < 1e-14;
        q = std::move(candidate);
        std::swap(at, next);
        damping = std::max(damping * 0.5, kMinDamping);
        if (stalled)
          break;
      } else {
        damping *= 4.0;
        if (damping > kMaxDamping)
          break;
      }
    }
    return q;
  }
};

PhIkResult PhDlsSolver::solve(const PhIkRequest &request) {
  const int n = coordinateCount();
  PhIkResult result;

  Targets targets;
  for (const PhIkTarget &target : request.targets)
    if (target.link >= 0 && target.link < static_cast<int>(_joints.size()))
      targets.list.push_back(target);
  // A radian of a target's turn weighs as much as the reach to it: on a 30 cm
  // arm, a degree off matters as much as 5 mm off.
  double reach = 0.0;
  for (const PhIkTarget &target : targets.list) {
    double along = 0.0;
    for (int i = target.link; i >= 0; i = _joints[i].parent)
      along += _joints[i].origin.p.norm() + _joints[i].anchor.norm();
    reach = std::max(reach, along);
  }
  targets.length = reach > 1e-6 ? reach : 1.0;

  Eigen::VectorXd seed = Eigen::VectorXd::Zero(n);
  for (int c = 0; c < n && c < static_cast<int>(request.seed.size()); ++c)
    if (std::isfinite(request.seed[c]))
      seed[c] = request.seed[c];

  std::vector<Eigen::VectorXd> starts{seed};
  if (!seed.isZero())
    starts.push_back(Eigen::VectorXd::Zero(n));
  std::mt19937 random(0x1c0ffee);
  for (int r = 0; r < request.restarts; ++r) {
    Eigen::VectorXd start = seed;
    for (const Joint &joint : _joints) {
      const int c = joint.coordinate;
      if (joint.dof == 3) {
        // A turn about a random axis, within the joint's cone.
        Vec3 axis(std::normal_distribution<double>()(random),
                  std::normal_distribution<double>()(random),
                  std::normal_distribution<double>()(random));
        axis = axis.norm() > 1e-9 ? Vec3(axis.normalized()) : Vec3::UnitX();
        const double most = joint.upper > 0.0 ? joint.upper : kPi;
        start.segment<3>(c) =
            axis * std::uniform_real_distribution<double>(0.0, most)(random);
      } else if (joint.dof == 1 && joint.limited)
        start[c] = std::uniform_real_distribution<double>(joint.lower,
                                                          joint.upper)(random);
      else if (joint.type == PhKinematicJointType::Revolute)
        start[c] = std::uniform_real_distribution<double>(-kPi, kPi)(random);
    }
    starts.push_back(std::move(start));
  }

  Eigen::VectorXd best;
  Evaluation bestAt;
  bool bestReached = false;
  for (const Eigen::VectorXd &start : starts) {
    Evaluation at;
    Eigen::VectorXd q = descend(start, targets, request, at, result.iterations);
    const bool got = reached(at, request);
    if (best.size() == 0 || (got && !bestReached) ||
        (got == bestReached && at.cost < bestAt.cost)) {
      best = std::move(q);
      bestAt = std::move(at);
      bestReached = got;
    }
    if (bestReached)
      break;
  }

  // A joint that turns freely comes back the turn nearest where it started,
  // not one whole revolution away.
  for (int c = 0; c < n; ++c) {
    const Joint &joint = _joints[_movers[c]];
    if (!joint.limited && joint.type == PhKinematicJointType::Revolute)
      best[c] = seed[c] + wrapAngle(best[c] - seed[c]);
  }

  result.coordinates.assign(best.data(), best.data() + best.size());
  result.reached = bestReached;
  result.positionError = bestAt.positionError;
  result.rotationError = bestAt.rotationError;
  return result;
}

class PhDlsProvider final : public PhKinematicsProvider {
public:
  std::string name() const override { return "dls"; }
  std::string displayName() const override { return "Damped Least Squares"; }

  std::unique_ptr<PhKinematicsSolver>
  createSolver(const PhKinematicModel &model) override {
    return std::make_unique<PhDlsSolver>(model);
  }
};

} // namespace

std::shared_ptr<PhKinematicsProvider> phCreateDlsKinematicsProvider() {
  return std::make_shared<PhDlsProvider>();
}
