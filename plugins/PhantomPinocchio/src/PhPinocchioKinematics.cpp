#include "PhPinocchioKinematics.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>
#include <span>
#include <string>

#include <pinocchio/algorithm/jacobian.hpp>
#include <pinocchio/algorithm/joint-configuration.hpp>
#include <pinocchio/algorithm/kinematics.hpp>
#include <pinocchio/multibody/data.hpp>
#include <pinocchio/multibody/model.hpp>

namespace pin = pinocchio;

namespace {

using Vec3 = Eigen::Vector3d;
using Quat = Eigen::Quaterniond;

constexpr double kPi = std::numbers::pi;
constexpr double kMaxStep = 0.5;
constexpr double kInitialDamping = 1e-2;
constexpr double kMinDamping = 1e-6;
constexpr double kMaxDamping = 1e3;

Quat fromRotationVector(const Vec3 &v) {
  const double angle = v.norm();
  return angle > 1e-12 ? Quat(Eigen::AngleAxisd(angle, v / angle))
                       : Quat::Identity();
}

Vec3 rotationVector(Quat q) {
  if (q.w() < 0.0)
    q.coeffs() = -q.coeffs();
  const Vec3 v = q.vec();
  const double s = v.norm();
  return s < 1e-12 ? Vec3(2.0 * v) : Vec3(v * (2.0 * std::atan2(s, q.w()) / s));
}

Eigen::Matrix3d skew(const Vec3 &v) {
  Eigen::Matrix3d m;
  m << 0, -v.z(), v.y(), v.z(), 0, -v.x(), -v.y(), v.x(), 0;
  return m;
}

double wrapAngle(double angle) {
  angle = std::remainder(angle, 2.0 * kPi);
  return angle <= -kPi ? angle + 2.0 * kPi : angle;
}

class PhPinocchioSolver final : public PhKinematicsSolver {
public:
  explicit PhPinocchioSolver(const PhKinematicModel &source)
      : _joints(source.joints), _start(source.coordinateIndices()),
        _n(source.coordinateCount()) {
    // Each link: the Pinocchio joint it rides on and where it is in that
    // joint's frame. A joint turns about its anchor, so Pinocchio's joint sits
    // at the anchor and the link is back from it by as much.
    _links.resize(_joints.size());
    _pinJoint.assign(_joints.size(), 0);
    for (size_t i = 0; i < _joints.size(); ++i) {
      const PhKinematicJoint &joint = _joints[i];
      const Link parent = joint.parent >= 0 ? _links[joint.parent] : Link{};
      const pin::SE3 origin(
          joint.origin.rotation.toEigen().normalized().toRotationMatrix(),
          joint.origin.position.toEigen());
      const pin::SE3 at = parent.placement * origin;
      const pin::SE3 toAnchor(Eigen::Matrix3d::Identity(),
                              joint.anchor.toEigen());
      const Vec3 axis = joint.axis.toEigen().normalized();
      const std::string name = "joint" + std::to_string(i);
      switch (joint.type) {
      case PhKinematicJointType::Revolute:
        _pinJoint[i] = _model.addJoint(parent.joint,
                                       pin::JointModelRevoluteUnaligned(axis),
                                       at * toAnchor, name);
        _links[i] = {_pinJoint[i], toAnchor.inverse()};
        break;
      case PhKinematicJointType::Prismatic:
        _pinJoint[i] = _model.addJoint(
            parent.joint, pin::JointModelPrismaticUnaligned(axis), at, name);
        _links[i] = {_pinJoint[i], pin::SE3::Identity()};
        break;
      case PhKinematicJointType::Ball:
        _pinJoint[i] = _model.addJoint(parent.joint, pin::JointModelSpherical(),
                                       at * toAnchor, name);
        _links[i] = {_pinJoint[i], toAnchor.inverse()};
        break;
      default:
        _links[i] = {parent.joint, at};
        break;
      }
    }
    _data = pin::Data(_model);
  }

  PhIkResult solve(const PhIkRequest &request) override;

private:
  struct Link {
    pin::JointIndex joint = 0; // 0: the model's frame
    pin::SE3 placement = pin::SE3::Identity();
  };
  struct Targets {
    std::vector<PhIkTarget> list;
    double length = 1.0;
  };
  struct Evaluation {
    Eigen::VectorXd error;
    double cost = 0.0;
    double positionError = 0.0;
    double rotationError = 0.0;
  };

  std::vector<PhKinematicJoint> _joints;
  std::vector<int> _start;
  int _n = 0;
  std::vector<Link> _links;
  std::vector<pin::JointIndex> _pinJoint;
  pin::Model _model;
  pin::Data _data{pin::Model()};

  // Pinocchio's configuration for a coordinate vector: a ball's rotation
  // vector as its quaternion.
  Eigen::VectorXd configuration(const Eigen::VectorXd &c) const {
    Eigen::VectorXd q = pin::neutral(_model);
    for (size_t i = 0; i < _joints.size(); ++i) {
      if (_start[i] < 0)
        continue;
      const int at = _model.idx_qs[_pinJoint[i]];
      if (_joints[i].type == PhKinematicJointType::Ball)
        q.segment<4>(at) = fromRotationVector(c.segment<3>(_start[i])).coeffs();
      else
        q[at] = c[_start[i]];
    }
    return q;
  }

  pin::SE3 linkFrame(size_t i) const {
    return _data.oMi[_links[i].joint] * _links[i].placement;
  }

  void evaluate(const Eigen::VectorXd &c, const Targets &targets,
                Evaluation &out) {
    pin::forwardKinematics(_model, _data, configuration(c));
    out.error.resize(static_cast<Eigen::Index>(targets.list.size() * 6));
    out.positionError = out.rotationError = 0.0;
    for (size_t t = 0; t < targets.list.size(); ++t) {
      const PhIkTarget &target = targets.list[t];
      const pin::SE3 at = linkFrame(static_cast<size_t>(target.link));
      const Vec3 dp = target.position.toEigen() - at.translation();
      const Vec3 dr = rotationVector(target.rotation.toEigen().normalized() *
                                     Quat(at.rotation()).inverse());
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

  // Rows per target, columns per coordinate: the link's origin moving (world
  // axes) and turning, from Pinocchio's joint Jacobians.
  Eigen::MatrixXd jacobian(const Eigen::VectorXd &c, const Targets &targets) {
    pin::computeJointJacobians(_model, _data, configuration(c));
    Eigen::MatrixXd j = Eigen::MatrixXd::Zero(
        static_cast<Eigen::Index>(targets.list.size() * 6), _n);
    pin::Data::Matrix6x joint(6, _model.nv);
    for (size_t t = 0; t < targets.list.size(); ++t) {
      const PhIkTarget &target = targets.list[t];
      const Link &link = _links[static_cast<size_t>(target.link)];
      if (link.joint == 0)
        continue;
      joint.setZero();
      pin::getJointJacobian(_model, _data, link.joint, pin::LOCAL_WORLD_ALIGNED,
                            joint);
      // From the joint's origin to the link's: v = v_o + w x (p - o).
      const Vec3 offset =
          linkFrame(static_cast<size_t>(target.link)).translation() -
          _data.oMi[link.joint].translation();
      const Eigen::MatrixXd linear =
          joint.topRows<3>() - skew(offset) * joint.bottomRows<3>();
      const auto row = static_cast<Eigen::Index>(t * 6);
      for (size_t i = 0; i < _joints.size(); ++i) {
        if (_start[i] < 0)
          continue;
        const int dof = _joints[i].dof();
        const int v = _model.idx_vs[_pinJoint[i]];
        for (int k = 0; k < dof; ++k) {
          j.block<3, 1>(row, _start[i] + k) =
              linear.col(v + k) * target.positionWeight;
          j.block<3, 1>(row + 3, _start[i] + k) =
              joint.bottomRows<3>().col(v + k) *
              (target.rotationWeight * targets.length);
        }
      }
    }
    return j;
  }

  // Within the joints' limits: a slide or a hinge clamped, a ball held to
  // its cone and twist (as the engine holds it).
  Eigen::VectorXd clamped(Eigen::VectorXd c) const {
    for (size_t i = 0; i < _joints.size(); ++i) {
      if (_start[i] < 0 || !_joints[i].limited())
        continue;
      std::span<double> mine(c.data() + _start[i],
                             static_cast<size_t>(_joints[i].dof()));
      _joints[i].clamp(mine);
    }
    return c;
  }

  // Moved by a step: added, and a ball's turn composed after its own.
  Eigen::VectorXd stepped(const Eigen::VectorXd &c,
                          const Eigen::VectorXd &dc) const {
    Eigen::VectorXd out = c + dc;
    for (size_t i = 0; i < _joints.size(); ++i)
      if (_start[i] >= 0 && _joints[i].type == PhKinematicJointType::Ball)
        out.segment<3>(_start[i]) =
            rotationVector(fromRotationVector(c.segment<3>(_start[i])) *
                           fromRotationVector(dc.segment<3>(_start[i])));
    return out;
  }

  int jointOf(int coordinate) const {
    for (size_t i = 0; i < _joints.size(); ++i)
      if (_start[i] >= 0 && coordinate >= _start[i] &&
          coordinate < _start[i] + _joints[i].dof())
        return static_cast<int>(i);
    return -1;
  }

  static bool reached(const Evaluation &at, const PhIkRequest &request) {
    return at.positionError <= request.positionTolerance &&
           at.rotationError <= request.rotationTolerance;
  }

  Eigen::VectorXd descend(Eigen::VectorXd c, const Targets &targets,
                          const PhIkRequest &request, Evaluation &at,
                          int &iterations) {
    c = clamped(std::move(c));
    evaluate(c, targets, at);
    if (_n == 0)
      return c;
    std::vector<double> weight(static_cast<size_t>(_n), 1.0);
    std::vector<int> owner(static_cast<size_t>(_n), -1);
    for (int k = 0; k < _n; ++k) {
      owner[k] = jointOf(k);
      if (owner[k] >= 0 && _joints[owner[k]].weight > 1e-9)
        weight[k] = _joints[owner[k]].weight;
    }
    double damping = kInitialDamping;
    Evaluation next;
    for (int step = 0; step < request.maxIterations; ++step) {
      if (reached(at, request))
        break;
      ++iterations;
      const Eigen::MatrixXd j = jacobian(c, targets);
      std::vector<bool> held(static_cast<size_t>(_n), false);
      Eigen::VectorXd forced = Eigen::VectorXd::Zero(_n);
      Eigen::VectorXd candidate = c;
      for (int pass = 0; pass <= _n; ++pass) {
        Eigen::MatrixXd free = j;
        for (int k = 0; k < _n; ++k)
          if (held[k])
            free.col(k).setZero();
          else
            free.col(k) /= weight[k];
        Eigen::MatrixXd a = free * free.transpose();
        a.diagonal().array() += damping * damping;
        Eigen::VectorXd dc =
            free.transpose() * a.ldlt().solve(at.error - j * forced);
        for (int k = 0; k < _n; ++k)
          dc[k] /= weight[k];
        dc += forced;
        const double largest = dc.cwiseAbs().maxCoeff();
        if (largest > kMaxStep)
          dc *= kMaxStep / largest;
        candidate = stepped(c, dc);
        bool newlyHeld = false;
        for (int k = 0; k < _n; ++k) {
          const PhKinematicJoint &joint = _joints[owner[k]];
          if (held[k] || !joint.limited() || joint.dof() != 1)
            continue;
          if (candidate[k] < joint.lower || candidate[k] > joint.upper) {
            held[k] = true;
            forced[k] =
                std::clamp(candidate[k], joint.lower, joint.upper) - c[k];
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
        c = std::move(candidate);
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
    return c;
  }
};

PhIkResult PhPinocchioSolver::solve(const PhIkRequest &request) {
  PhIkResult result;
  Targets targets;
  for (const PhIkTarget &target : request.targets)
    if (target.link >= 0 && target.link < static_cast<int>(_joints.size()))
      targets.list.push_back(target);
  // A radian weighs as much as the reach to the target (as the engine's).
  double reach = 0.0;
  for (const PhIkTarget &target : targets.list) {
    double along = 0.0;
    for (int i = target.link; i >= 0; i = _joints[i].parent)
      along += _joints[i].origin.position.norm() + _joints[i].anchor.norm();
    reach = std::max(reach, along);
  }
  targets.length = reach > 1e-6 ? reach : 1.0;

  Eigen::VectorXd seed = Eigen::VectorXd::Zero(_n);
  for (int k = 0; k < _n && k < static_cast<int>(request.seed.size()); ++k)
    if (std::isfinite(request.seed[k]))
      seed[k] = request.seed[k];
  std::vector<Eigen::VectorXd> starts{seed};
  if (!seed.isZero())
    starts.push_back(Eigen::VectorXd::Zero(_n));
  std::mt19937 random(0x1c0ffee);
  for (int r = 0; r < request.restarts; ++r) {
    Eigen::VectorXd start = seed;
    for (size_t i = 0; i < _joints.size(); ++i) {
      const PhKinematicJoint &joint = _joints[i];
      const int k = _start[i];
      if (k < 0)
        continue;
      if (joint.type == PhKinematicJointType::Ball) {
        Vec3 axis(std::normal_distribution<double>()(random),
                  std::normal_distribution<double>()(random),
                  std::normal_distribution<double>()(random));
        axis = axis.norm() > 1e-9 ? Vec3(axis.normalized()) : Vec3::UnitX();
        const double most = joint.upper > 0.0 ? joint.upper : kPi;
        start.segment<3>(k) =
            axis * std::uniform_real_distribution<double>(0.0, most)(random);
      } else if (joint.limited())
        start[k] = std::uniform_real_distribution<double>(joint.lower,
                                                          joint.upper)(random);
      else if (joint.type == PhKinematicJointType::Revolute)
        start[k] = std::uniform_real_distribution<double>(-kPi, kPi)(random);
    }
    starts.push_back(std::move(start));
  }

  Eigen::VectorXd best;
  Evaluation bestAt;
  bool bestReached = false;
  for (const Eigen::VectorXd &start : starts) {
    Evaluation at;
    Eigen::VectorXd c = descend(start, targets, request, at, result.iterations);
    const bool got = reached(at, request);
    if (best.size() == 0 || (got && !bestReached) ||
        (got == bestReached && at.cost < bestAt.cost)) {
      best = std::move(c);
      bestAt = std::move(at);
      bestReached = got;
    }
    if (bestReached)
      break;
  }
  for (size_t i = 0; i < _joints.size(); ++i)
    if (_start[i] >= 0 && !_joints[i].limited() &&
        _joints[i].type == PhKinematicJointType::Revolute)
      best[_start[i]] =
          seed[_start[i]] + wrapAngle(best[_start[i]] - seed[_start[i]]);

  result.coordinates.assign(best.data(), best.data() + best.size());
  result.reached = bestReached;
  result.positionError = bestAt.positionError;
  result.rotationError = bestAt.rotationError;
  return result;
}

class PhPinocchioProvider final : public PhKinematicsProvider {
public:
  std::string name() const override { return kPhPinocchioProvider; }
  std::string displayName() const override { return "Pinocchio"; }

  std::unique_ptr<PhKinematicsSolver>
  createSolver(const PhKinematicModel &model) override {
    return std::make_unique<PhPinocchioSolver>(model);
  }
};

} // namespace

std::shared_ptr<PhKinematicsProvider> phCreatePinocchioKinematicsProvider() {
  return std::make_shared<PhPinocchioProvider>();
}
